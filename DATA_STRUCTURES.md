# Documenting the Usage of Collection Class Data Structures

CIS 22C Extra Credit: OpenFlights Air Travel Database web application.
All structures are declared in `src/database.hpp`; entities are in `src/models.hpp`.

## 1. Which C++ data structures collect the basic entities?

### A. Airlines
| Structure | Purpose |
|---|---|
| `std::vector<std::shared_ptr<Airline>>` | Master list in file order (6,162 airlines). |
| `std::unordered_map<int, std::shared_ptr<Airline>>` | Hash index by OpenFlights Airline ID; links routes to airlines in O(1) average time. |
| `std::map<std::string, std::vector<std::shared_ptr<Airline>>>` | Ordered (red-black tree) index by IATA code. Lookup is O(log n), and an in-order traversal produces report 2.2a already sorted. The value is a vector because IATA codes are **not unique**: 320 codes belong to more than one airline. Each list is ranked by route count, then active status, so a search for `AA` returns American Airlines. |
| `std::unordered_map<std::string, std::shared_ptr<Airline>>` | ICAO index, used only as a fallback when a route has no airline ID. |

### B. Airports
| Structure | Purpose |
|---|---|
| `std::vector<std::shared_ptr<Airport>>` | Master list (7,698 airports). |
| `std::unordered_map<int, std::shared_ptr<Airport>>` | Hash index by OpenFlights Airport ID. |
| `std::map<std::string, std::shared_ptr<Airport>>` | Ordered index by the unique IATA code: lookup (1.2) and report 2.2b. |
| `std::unordered_map<std::string, std::shared_ptr<Airport>>` | ICAO fallback index. |

### C. Routes
| Structure | Purpose |
|---|---|
| `std::vector<Route>` | All 67,663 routes stored contiguously. |
| `std::unordered_map<int, std::vector<std::size_t>>` × 4 | Adjacency indexes holding positions in the route vector: **by airline** (report 2.1a), **by airport, either end** (report 2.1b), **outgoing by source airport** and **incoming by destination airport**. The last two make the routes a directed graph in adjacency-list form. The one-hop search is a hash join of `outgoing[S]` and `incoming[D]` keyed on the intermediate airport X. |

Positions (`std::size_t`) are stored instead of pointers into the vector because a vector may reallocate while it is being filled.

## 2. How are routes linked to an airline and to the start and end airports?

**Both numeric IDs and smart pointers.**

* Each `Route` keeps the numeric OpenFlights IDs exactly as read from `routes.dat` (`airlineId`, `sourceId`, `destId`), plus the codes as written.
* While loading, each ID is resolved **once** through the ID hash maps into `std::shared_ptr<const Airline>` / `std::shared_ptr<const Airport>` members (`airline`, `source`, `dest`).
* Reports and the graph search follow the pointer directly instead of hashing the ID again.
* `shared_ptr` guarantees the airline or airport outlives every route that refers to it (no dangling pointers). `const` stops a route from modifying the entity it points to.
* When `routes.dat` has `\N` instead of an ID (479 airline IDs, 423 airport IDs), the route is linked by its IATA/ICAO code instead. 571 routes reference airports that are not in `airports.dat`; they are kept but left out of the graph.

## 3. Change the assumptions

Each change is relative to the original design; they are not cumulative.

### 3.1 The size of each airline and airport record increases 1000×
Records grow from about 100 bytes to about 100 KB, roughly 1.4 GB for all entities.
* The collections already hold `shared_ptr`s, so records are never copied and the indexes and route links stay the same size. That part of the design still holds.
* Apply a **hot/cold split**: keep only the fields the reports and searches need (ID, codes, name, city, country, coordinates, counts) in memory. Move the bulky fields to disk or a database and load them lazily when a single entity is retrieved (1.1 and 1.2), through an **LRU cache**.
* Reports 2.2a and 2.2b should stream or paginate instead of building one huge response in memory.

### 3.2 The number of airlines and airports increases 1000×
About 6 million airlines and 7.7 million airports.
* A `std::map` lookup only grows from about 13 to about 23 comparisons, but every tree node is a separate heap allocation of about 64 bytes plus the key, with poor cache locality. Replace it with a **sorted vector (flat map)** built once and searched with `std::lower_bound`, or a B-tree.
* IDs are dense integers, so replace the ID hash maps with a **plain vector indexed by ID** (direct addressing): O(1) with no hashing.
* Three-letter codes can no longer be unique (only 17,576 exist), so lookups must key on ICAO, or on code + country, and return several matches. Name search needs a real prefix index (a trie) instead of a linear scan.
* A `shared_ptr` per entity (control block plus atomic reference count) becomes significant overhead. Own entities with `std::unique_ptr` in one vector, or store them by value, and let routes link by 32-bit index.

### 3.3 The number of routes increases 1000×
About 67 million routes.
* Today a `Route` holds three code strings, an equipment string and three `shared_ptr`s (about 200 bytes), which would be over 13 GB. Shrink it to a **16-byte plain struct**: 32-bit airline, source and destination indices plus packed codeshare and stops flags, with equipment moved to a side table.
* Replace `unordered_map<int, vector<size_t>>` with a **CSR (compressed sparse row) graph**: one offsets array plus one edge array sorted by source airport, and the same for incoming edges. That removes per-vector overhead and is cache-friendly.
* **Pre-aggregate** route counts per (airline, airport) pair at load time, so reports 2.1a and 2.1b do not rescan millions of routes per request.
* The one-hop search is already a hash join on out(S) and in(D), so its cost grows with the degree of S and D, not with the total route count. It still benefits from CSR's contiguous edges.

### 3.4 The ratio of (retrievals + reports) to updates changes from 100:1 to 1:100
The current design is read-optimized: load once, build many derived indexes (four route indexes, ordered maps, cached route counts) and serve reads with no locks. When writes dominate:
* **Keep only essential indexes** (ID and IATA hash maps). Every extra index is extra work on every write. Compute reports on demand, or cache them and invalidate on write.
* Add **concurrency control**: a `std::shared_mutex` (many readers, one writer), or sharded locks per collection.
* Avoid structures with O(n) inserts or deletes: no sorted vectors, and no deleting from the middle of `std::vector<Route>`. Use `std::unordered_map<routeId, Route>` or a slot vector with a free list.
* Link routes by **ID or `std::weak_ptr`** instead of `shared_ptr`, so deleting an airline or airport is not silently blocked by routes keeping it alive, and stale links are detectable.
* Persist updates with an append-only **write-ahead log** so they survive a restart.

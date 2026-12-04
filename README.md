# OpenFlights Air Travel Database: C++ web application

A CIS 22C extra-credit project. A C++17 server loads the OpenFlights airline, airport and route data into memory and serves a JSON API plus a single-page website on port 8080.

* No external C++ libraries: the HTTP server is written directly on Winsock (Windows) or BSD sockets (Linux/macOS), with a thread pool so many browsers can use it at once.
* Front end: plain HTML/CSS/JavaScript in `public/`. Maps use Leaflet with Esri Light Gray tiles.
* Data: `data/airlines.dat`, `data/airports.dat`, `data/routes.dat` from https://openflights.org/data.php.

## Run it locally (Windows)

Requires MSYS2 g++ (`C:\msys64\ucrt64\bin` on PATH).

```powershell
.\build.ps1 -Run
```

Then open http://localhost:8080.

On Linux/macOS: `make run`.

## Set your name and student ID (requirement 2.3)

Edit `student.txt`:

```
name: Jane Doe
id: 20123456
```

or set the `STUDENT_NAME` and `STUDENT_ID` environment variables (these win). To show your photo on the About page, save it as `public/me.jpg`.

## Features and where to find them

| Requirement | In the website | API |
|---|---|---|
| 1.1 Airline by IATA code | Explore › Airline | `/api/airline?iata=AA` |
| 1.2 Airport by IATA code | Explore › Airport | `/api/airport?iata=SFO` |
| 2.1a Airports reached by an airline, by # routes | Explore › Airline (table under the map) | `/api/report/airline?iata=AA` |
| 2.1b Airlines serving an airport, by # routes | Explore › Airport (table under the map) | `/api/report/airport?iata=SFO` |
| 2.2a All airlines by IATA code | Explore › Airline (no code), Order by IATA code | `/api/report/airlines` |
| 2.2b All airports by IATA code | Explore › Airport (no code), Order by IATA code | `/api/report/airports` |
| 2.3 Get ID | About | `/api/id` |
| IV.1 Get Code | Code | `/api/code`, `/api/code/file?name=main.cpp`, `/api/code/all` |
| IV.2 One-hop report (pairs ordered by air miles, map of top 5 hubs) | One-Hop | `/api/onehop?src=SFO&dst=JFK` |
| IV.3 Look & feel | Whole site | |

Every report also downloads as CSV: add `&format=csv` (or `?format=csv`), or use the **Download CSV** buttons.

### Usage notes (for the Canvas submission)

* **Search anywhere:** press `Ctrl K` (or `/`) for a Spotlight-style search over airports, airlines and pages.
* **Deep links:** every view has its own URL, e.g. `/#/explore/airline/LH`, `/#/onehop/SJC/BOS`, `/#/explore/airport` (full list; toggle IATA code / Routes).
* **Tables:** click a column header to sort, type in *Filter* to search, and click a row to open that airline or airport.
* **Maps:** click a map to enable scroll-wheel zoom; click any dot for details.
* **One-hop:** click one of the top-5 hub cards to filter the pair table to that connecting airport.
* **Shared IATA codes:** 320 IATA codes belong to more than one airline. Lookups return the one with the most routes, and the page lists the others.

## Deploy (option 3: on the web)

The repo contains a `Dockerfile` and a Render blueprint (`render.yaml`).

1. Push this folder to a GitHub repository.
2. On https://render.com create a **New › Blueprint** (or **Web Service › Docker**) from that repository. The free plan is enough.
3. Set `STUDENT_NAME` and `STUDENT_ID` in the service's environment.
4. Render builds the image with `make` on Linux and gives you a public URL. The server reads Render's `$PORT` automatically.

Option 2 (expose port 8080 from your PC): run the server, then `ngrok http 8080` and share the https URL ngrok prints.

## Project layout

```
src/models.hpp        Airline, Airport, Route entities
src/csv.hpp           CSV parsing and writing
src/json.hpp          Minimal JSON writer
src/database.hpp/cpp  Collections, indexes, reports, one-hop graph search
src/http_server.*     Socket-level multi-threaded HTTP server
src/main.cpp          API endpoints
public/               Website (index.html, styles.css, app.js)
data/                 OpenFlights .dat files
DATA_STRUCTURES.md    Answers to part V (data structures and abstractions)
```

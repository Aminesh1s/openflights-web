// main.cpp - OpenFlights Air Travel Database web application.
//
// Loads the OpenFlights data into memory, then serves a JSON API and the
// single-page front end (public/) on port 8080 (or $PORT when deployed).
//
// API overview
//   GET /api/airline?iata=AA                 1.1  Airline entity
//   GET /api/airport?iata=SFO                1.2  Airport entity
//   GET /api/report/airline?iata=AA          2.1a Airports served by an airline, by # routes
//   GET /api/report/airport?iata=SFO         2.1b Airlines serving an airport, by # routes
//   GET /api/report/airlines                 2.2a All airlines ordered by IATA code
//   GET /api/report/airports                 2.2b All airports ordered by IATA code
//   GET /api/id                              2.3  Student name and De Anza ID
//   GET /api/code, /api/code/file, /api/code/all   Get Code
//   GET /api/onehop?src=SFO&dst=JFK          One-hop report
//   GET /api/search?q=san, /api/stats, /api/geo    Front-end helpers
//   Any report also accepts &format=csv to download it as a CSV file.
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <thread>

#include "csv.hpp"
#include "database.hpp"
#include "http_server.hpp"
#include "json.hpp"

namespace fs = std::filesystem;

namespace {

std::string env(const char* name, const std::string& fallback) {
    const char* v = std::getenv(name);
    return (v && *v) ? std::string(v) : fallback;
}

std::string fmtMiles(double miles) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.1f", miles);
    return buf;
}

// ------------------------------------------------------------ JSON shapes

void writeAirline(JsonWriter& j, const Airline& a) {
    j.beginObject()
        .field("id", a.id)
        .field("name", a.name)
        .field("alias", a.alias)
        .field("iata", a.iata)
        .field("icao", a.icao)
        .field("callsign", a.callsign)
        .field("country", a.country)
        .field("active", a.active)
        .field("routeCount", a.routeCount)
        .endObject();
}

void writeAirport(JsonWriter& j, const Airport& a) {
    j.beginObject()
        .field("id", a.id)
        .field("name", a.name)
        .field("city", a.city)
        .field("country", a.country)
        .field("iata", a.iata)
        .field("icao", a.icao)
        .field("latitude", a.latitude)
        .field("longitude", a.longitude)
        .field("altitude", a.altitude)
        .field("timezone", a.timezone)
        .field("dst", a.dst)
        .field("tz", a.tzDatabase)
        .field("type", a.type)
        .field("source", a.source)
        .field("routeCount", a.routeCount)
        .endObject();
}

const std::vector<std::string> kAirlineCsvHeader = {"OpenFlights ID", "Name", "Alias", "IATA", "ICAO",
                                                    "Callsign", "Country", "Active"};
std::vector<std::string> airlineCsvCells(const Airline& a) {
    return {std::to_string(a.id), a.name, a.alias, a.iata, a.icao, a.callsign, a.country, a.active};
}

const std::vector<std::string> kAirportCsvHeader = {"OpenFlights ID", "Name", "City", "Country", "IATA",
                                                    "ICAO", "Latitude", "Longitude", "Altitude (ft)",
                                                    "Timezone", "DST", "Tz database", "Type", "Source"};
std::vector<std::string> airportCsvCells(const Airport& a) {
    std::ostringstream lat, lon;
    lat.precision(10);
    lon.precision(10);
    lat << a.latitude;
    lon << a.longitude;
    return {std::to_string(a.id), a.name, a.city, a.country, a.iata, a.icao, lat.str(), lon.str(),
            std::to_string(a.altitude), a.timezone, a.dst, a.tzDatabase, a.type, a.source};
}

HttpResponse csvResponse(const std::string& body, const std::string& filename) {
    HttpResponse r = HttpResponse::text(body, "text/csv; charset=utf-8");
    r.headers.emplace_back("Content-Disposition", "attachment; filename=\"" + filename + "\"");
    return r;
}

bool wantsCsv(const HttpRequest& req) { return req.param("format") == "csv"; }

// ---------------------------------------------------------- student info

struct Student {
    std::string name = "Your Name";
    std::string id = "00000000";
    std::string school = "De Anza College";
    std::string course = "CIS 22C - Data Abstraction and Structures";
};

// Reads student.txt ("name: ..." / "id: ..." lines); env vars win.
Student loadStudent() {
    Student s;
    std::ifstream in("student.txt");
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto colon = line.find(':');
        if (colon == std::string::npos || line[0] == '#') continue;
        std::string key = FlightDatabase::upper(line.substr(0, colon));
        std::string value = line.substr(colon + 1);
        value.erase(0, value.find_first_not_of(" \t"));
        if (key == "NAME") s.name = value;
        else if (key == "ID") s.id = value;
        else if (key == "SCHOOL") s.school = value;
        else if (key == "COURSE") s.course = value;
    }
    s.name = env("STUDENT_NAME", s.name);
    s.id = env("STUDENT_ID", s.id);
    return s;
}

// ------------------------------------------------------------ source code

struct SourceFile {
    std::string name;
    std::string text;
    std::size_t lines = 0;
};

std::vector<SourceFile> loadSources(const std::string& dir) {
    std::vector<SourceFile> files;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file()) continue;
        std::string ext = entry.path().extension().string();
        if (ext != ".cpp" && ext != ".hpp" && ext != ".h") continue;
        std::ifstream in(entry.path(), std::ios::binary);
        std::ostringstream ss;
        ss << in.rdbuf();
        SourceFile f;
        f.name = entry.path().filename().string();
        f.text = ss.str();
        f.lines = static_cast<std::size_t>(std::count(f.text.begin(), f.text.end(), '\n'));
        files.push_back(std::move(f));
    }
    std::sort(files.begin(), files.end(), [](const SourceFile& a, const SourceFile& b) {
        if ((a.name == "main.cpp") != (b.name == "main.cpp")) return a.name == "main.cpp";
        return a.name < b.name;
    });
    return files;
}

}  // namespace

int main() {
    const int port = std::atoi(env("PORT", "8080").c_str());
    const std::string dataDir = env("DATA_DIR", "data");
    const std::string publicDir = env("PUBLIC_DIR", "public");
    const std::string srcDir = env("SRC_DIR", "src");

    FlightDatabase db;
    std::string error;
    std::cout << "Loading OpenFlights data from '" << dataDir << "'..." << std::endl;
    if (!db.load(dataDir, error)) {
        std::cerr << "Failed to load data: " << error << std::endl;
        return 1;
    }
    const LoadStats& st = db.stats();
    std::cout << "  " << st.airlines << " airlines, " << st.airports << " airports, " << st.routes
              << " routes (" << st.routesUnresolved << " routes reference unknown airports) in "
              << static_cast<int>(st.millis) << " ms" << std::endl;

    const Student student = loadStudent();
    const std::vector<SourceFile> sources = loadSources(srcDir);

    std::size_t threads = std::max<std::size_t>(8, std::thread::hardware_concurrency() * 2);
    HttpServer server(port, threads);
    server.setStaticDirectory(publicDir);

    // ---------------------------------------------------- 1.1 airline
    server.get("/api/airline", [&](const HttpRequest& req) {
        std::string code = req.param("iata");
        auto airline = db.findAirline(code);
        if (!airline) return HttpResponse::error(404, "No airline with IATA code '" + code + "'");
        JsonWriter j;
        j.beginObject().key("airline");
        writeAirline(j, *airline);
        j.key("sharesCode").beginArray();
        for (const auto& other : db.airlinesSharingCode(code)) {
            if (other->id != airline->id) writeAirline(j, *other);
        }
        j.endArray().endObject();
        return HttpResponse::json(j.str());
    });

    // ---------------------------------------------------- 1.2 airport
    server.get("/api/airport", [&](const HttpRequest& req) {
        std::string code = req.param("iata");
        auto airport = db.findAirport(code);
        if (!airport) return HttpResponse::error(404, "No airport with IATA code '" + code + "'");
        JsonWriter j;
        j.beginObject().key("airport");
        writeAirport(j, *airport);
        j.endObject();
        return HttpResponse::json(j.str());
    });

    // ------------------------- 2.1a airports reached by an airline, by routes
    server.get("/api/report/airline", [&](const HttpRequest& req) {
        std::string code = req.param("iata");
        auto airline = db.findAirline(code);
        if (!airline) return HttpResponse::error(404, "No airline with IATA code '" + code + "'");
        auto rows = db.airportsServedBy(*airline);

        if (wantsCsv(req)) {
            csv::Writer w;
            w.row({"Airline", airline->name, airline->iata});
            w.row({"Rank", "Airport IATA", "Airport", "City", "Country", "# routes", "Departures", "Arrivals"});
            int rank = 0;
            for (const auto& r : rows) {
                w.row({std::to_string(++rank), r.entity->iata, r.entity->name, r.entity->city,
                       r.entity->country, std::to_string(r.routes), std::to_string(r.departures),
                       std::to_string(r.arrivals)});
            }
            return csvResponse(w.str(), "airline_" + airline->iata + "_airports.csv");
        }

        JsonWriter j;
        j.beginObject().key("airline");
        writeAirline(j, *airline);
        j.field("totalRoutes", static_cast<int>(db.routesOfAirline(airline->id).size()));
        j.key("airports").beginArray();
        for (const auto& r : rows) {
            const Airport& a = *r.entity;
            j.beginObject()
                .field("iata", a.iata).field("icao", a.icao).field("name", a.name)
                .field("city", a.city).field("country", a.country)
                .field("lat", a.latitude).field("lon", a.longitude)
                .field("routes", r.routes).field("departures", r.departures).field("arrivals", r.arrivals)
                .endObject();
        }
        j.endArray();
        // Distinct airport pairs for the route map.
        std::set<std::pair<int, int>> seen;
        j.key("segments").beginArray();
        for (std::size_t idx : db.routesOfAirline(airline->id)) {
            const Route& r = db.routes()[idx];
            if (!r.resolved()) continue;
            auto key = std::minmax(r.source->id, r.dest->id);
            if (!seen.insert(key).second) continue;
            j.beginArray()
                .value(r.source->latitude).value(r.source->longitude)
                .value(r.dest->latitude).value(r.dest->longitude)
                .endArray();
        }
        j.endArray().endObject();
        return HttpResponse::json(j.str());
    });

    // ------------------------- 2.1b airlines serving an airport, by routes
    server.get("/api/report/airport", [&](const HttpRequest& req) {
        std::string code = req.param("iata");
        auto airport = db.findAirport(code);
        if (!airport) return HttpResponse::error(404, "No airport with IATA code '" + code + "'");
        auto rows = db.airlinesServing(*airport);

        if (wantsCsv(req)) {
            csv::Writer w;
            w.row({"Airport", airport->name, airport->iata});
            w.row({"Rank", "Airline IATA", "Airline", "Country", "Active", "# routes", "Departures", "Arrivals"});
            int rank = 0;
            for (const auto& r : rows) {
                w.row({std::to_string(++rank), r.entity->iata, r.entity->name, r.entity->country,
                       r.entity->active, std::to_string(r.routes), std::to_string(r.departures),
                       std::to_string(r.arrivals)});
            }
            return csvResponse(w.str(), "airport_" + airport->iata + "_airlines.csv");
        }

        int total = 0;
        for (const auto& r : rows) total += r.routes;
        JsonWriter j;
        j.beginObject().key("airport");
        writeAirport(j, *airport);
        j.field("totalRoutes", total);
        j.key("airlines").beginArray();
        for (const auto& r : rows) {
            const Airline& a = *r.entity;
            j.beginObject()
                .field("iata", a.iata).field("icao", a.icao).field("name", a.name)
                .field("country", a.country).field("active", a.active)
                .field("routes", r.routes).field("departures", r.departures).field("arrivals", r.arrivals)
                .endObject();
        }
        j.endArray();
        // Nonstop destinations for the route map.
        std::map<int, std::pair<std::shared_ptr<const Airport>, int>> dests;
        for (std::size_t idx : db.routesFromAirport(airport->id)) {
            const Route& r = db.routes()[idx];
            if (!r.dest) continue;
            auto& d = dests[r.dest->id];
            d.first = r.dest;
            d.second++;
        }
        j.key("destinations").beginArray();
        for (const auto& kv : dests) {
            const Airport& d = *kv.second.first;
            j.beginObject()
                .field("iata", d.iata).field("name", d.name).field("city", d.city).field("country", d.country)
                .field("lat", d.latitude).field("lon", d.longitude)
                .field("routes", kv.second.second)
                .field("miles", FlightDatabase::milesBetween(*airport, d))
                .endObject();
        }
        j.endArray().endObject();
        return HttpResponse::json(j.str());
    });

    // ------------------------------------------- 2.2a airlines by IATA
    server.get("/api/report/airlines", [&](const HttpRequest& req) {
        auto list = db.airlinesByIata();
        if (wantsCsv(req)) {
            csv::Writer w;
            w.row(kAirlineCsvHeader);
            for (const auto& a : list) w.row(airlineCsvCells(*a));
            return csvResponse(w.str(), "airlines_by_iata.csv");
        }
        JsonWriter j;
        j.beginObject().field("count", list.size()).key("airlines").beginArray();
        for (const auto& a : list) writeAirline(j, *a);
        j.endArray().endObject();
        return HttpResponse::json(j.str());
    });

    // ------------------------------------------- 2.2b airports by IATA
    server.get("/api/report/airports", [&](const HttpRequest& req) {
        auto list = db.airportsByIata();
        if (wantsCsv(req)) {
            csv::Writer w;
            w.row(kAirportCsvHeader);
            for (const auto& a : list) w.row(airportCsvCells(*a));
            return csvResponse(w.str(), "airports_by_iata.csv");
        }
        JsonWriter j;
        j.beginObject().field("count", list.size()).key("airports").beginArray();
        for (const auto& a : list) writeAirport(j, *a);
        j.endArray().endObject();
        return HttpResponse::json(j.str());
    });

    // ------------------------------------------------------- 2.3 Get ID
    server.get("/api/id", [&](const HttpRequest&) {
        JsonWriter j;
        j.beginObject()
            .field("name", student.name)
            .field("studentId", student.id)
            .field("school", student.school)
            .field("course", student.course)
            .endObject();
        return HttpResponse::json(j.str());
    });

    // --------------------------------------------------------- Get Code
    server.get("/api/code", [&](const HttpRequest&) {
        JsonWriter j;
        std::size_t totalLines = 0;
        j.beginObject().key("files").beginArray();
        for (const auto& f : sources) {
            totalLines += f.lines;
            j.beginObject().field("name", f.name).field("lines", f.lines).field("bytes", f.text.size()).endObject();
        }
        j.endArray().field("totalLines", totalLines).endObject();
        return HttpResponse::json(j.str());
    });

    server.get("/api/code/file", [&](const HttpRequest& req) {
        std::string name = req.param("name");
        for (const auto& f : sources) {
            if (f.name == name) return HttpResponse::text(f.text);
        }
        return HttpResponse::error(404, "No source file named '" + name + "'");
    });

    server.get("/api/code/all", [&](const HttpRequest& req) {
        std::string all;
        for (const auto& f : sources) {
            all += "// " + std::string(76, '=') + "\n// " + f.name + "\n// " + std::string(76, '=') + "\n\n";
            all += f.text;
            all += "\n\n";
        }
        HttpResponse r = HttpResponse::text(all);
        if (req.param("download") == "1") {
            r.headers.emplace_back("Content-Disposition", "attachment; filename=\"openflights_cpp_source.txt\"");
        }
        return r;
    });

    // ------------------------------------------------------ One-hop report
    server.get("/api/onehop", [&](const HttpRequest& req) {
        auto src = db.findAirport(req.param("src"));
        auto dst = db.findAirport(req.param("dst"));
        if (!src) return HttpResponse::error(404, "No airport with IATA code '" + req.param("src") + "'");
        if (!dst) return HttpResponse::error(404, "No airport with IATA code '" + req.param("dst") + "'");
        if (src->id == dst->id) return HttpResponse::error(400, "Source and destination must differ");

        OneHopResult result = db.oneHop(*src, *dst);

        if (wantsCsv(req)) {
            csv::Writer w;
            w.row({"Rank", "From", "Via", "To", "Leg 1 airline", "Leg 2 airline", "Leg 1 miles",
                   "Leg 2 miles", "Total miles"});
            int rank = 0;
            for (const auto& p : result.pairs) {
                w.row({std::to_string(++rank), src->iata, p.first->dest->iata, dst->iata,
                       p.first->airlineCode, p.second->airlineCode, fmtMiles(p.leg1Miles),
                       fmtMiles(p.leg2Miles), fmtMiles(p.totalMiles())});
            }
            return csvResponse(w.str(), "onehop_" + src->iata + "_" + dst->iata + ".csv");
        }

        auto airlineName = [](const Route& r) { return r.airline ? r.airline->name : r.airlineCode; };
        const std::size_t kMaxPairs = 5000;
        JsonWriter j;
        j.beginObject().key("source");
        writeAirport(j, *src);
        j.key("dest");
        writeAirport(j, *dst);
        j.field("directMiles", result.directMiles);
        j.key("direct").beginArray();
        for (const Route* r : result.directRoutes) {
            j.beginObject().field("airline", r->airlineCode).field("airlineName", airlineName(*r)).endObject();
        }
        j.endArray();
        j.field("totalPairs", result.pairs.size());
        j.field("truncated", result.pairs.size() > kMaxPairs);
        j.key("hubs").beginArray();
        for (const auto& h : result.hubs) {
            const Airport& a = *h.airport;
            j.beginObject()
                .field("iata", a.iata).field("name", a.name).field("city", a.city).field("country", a.country)
                .field("lat", a.latitude).field("lon", a.longitude)
                .field("routes", h.routes()).field("inbound", h.inboundRoutes).field("outbound", h.outboundRoutes)
                .field("pairs", h.pairs).field("miles", h.totalMiles)
                .endObject();
        }
        j.endArray();
        j.key("pairs").beginArray();
        for (std::size_t i = 0; i < result.pairs.size() && i < kMaxPairs; ++i) {
            const HopPair& p = result.pairs[i];
            j.beginObject()
                .field("via", p.first->dest->iata)
                .field("viaCity", p.first->dest->city)
                .field("airline1", p.first->airlineCode).field("airline1Name", airlineName(*p.first))
                .field("airline2", p.second->airlineCode).field("airline2Name", airlineName(*p.second))
                .field("leg1", p.leg1Miles).field("leg2", p.leg2Miles).field("total", p.totalMiles())
                .field("equipment1", p.first->equipment).field("equipment2", p.second->equipment)
                .endObject();
        }
        j.endArray().endObject();
        return HttpResponse::json(j.str());
    });

    // ------------------------------------------------- front-end helpers
    server.get("/api/search", [&](const HttpRequest& req) {
        std::string q = req.param("q");
        std::string type = req.param("type", "all");
        JsonWriter j;
        j.beginObject();
        j.key("airports").beginArray();
        if (type != "airline") {
            for (const auto& a : db.searchAirports(q, 7)) {
                j.beginObject().field("iata", a->iata).field("name", a->name).field("city", a->city)
                    .field("country", a->country).field("routes", a->routeCount).endObject();
            }
        }
        j.endArray().key("airlines").beginArray();
        if (type != "airport") {
            for (const auto& a : db.searchAirlines(q, 7)) {
                j.beginObject().field("iata", a->iata).field("name", a->name).field("country", a->country)
                    .field("active", a->active).field("routes", a->routeCount).endObject();
            }
        }
        j.endArray().endObject();
        return HttpResponse::json(j.str());
    });

    server.get("/api/stats", [&](const HttpRequest&) {
        JsonWriter j;
        j.beginObject()
            .field("airlines", st.airlines).field("airports", st.airports).field("routes", st.routes)
            .field("countries", st.countries).field("loadMillis", st.millis);
        j.key("topAirports").beginArray();
        for (const auto& a : db.topAirports(10)) {
            j.beginObject().field("iata", a->iata).field("name", a->name).field("city", a->city)
                .field("country", a->country).field("routes", a->routeCount).endObject();
        }
        j.endArray().key("topAirlines").beginArray();
        for (const auto& a : db.topAirlines(10)) {
            j.beginObject().field("iata", a->iata).field("name", a->name).field("country", a->country)
                .field("routes", a->routeCount).endObject();
        }
        j.endArray().endObject();
        return HttpResponse::json(j.str());
    });

    // Airport dots and a sample of busy routes for the animated hero map.
    server.get("/api/geo", [&](const HttpRequest&) {
        JsonWriter j;
        j.beginObject().key("airports").beginArray();
        for (const auto& a : db.airports()) {
            if (a->routeCount == 0) continue;
            j.beginArray().value(a->latitude).value(a->longitude).value(a->routeCount).endArray();
        }
        j.endArray();
        j.key("arcs").beginArray();
        std::set<std::pair<int, int>> seen;
        std::size_t emitted = 0;
        for (const auto& hub : db.topAirports(40)) {
            std::size_t perHub = 0;
            for (std::size_t idx : db.routesFromAirport(hub->id)) {
                const Route& r = db.routes()[idx];
                if (!r.dest || r.dest->routeCount < 120) continue;
                if (FlightDatabase::milesBetween(*r.source, *r.dest) < 600) continue;
                if (!seen.insert(std::minmax(r.source->id, r.dest->id)).second) continue;
                j.beginArray().value(r.source->latitude).value(r.source->longitude)
                    .value(r.dest->latitude).value(r.dest->longitude).endArray();
                ++perHub;
                ++emitted;
                if (perHub >= 8 || emitted >= 320) break;
            }
            if (emitted >= 320) break;
        }
        j.endArray().endObject();
        HttpResponse r = HttpResponse::json(j.str());
        r.headers.emplace_back("Cache-Control", "public, max-age=3600");
        return r;
    });

    server.get("/api/health", [&](const HttpRequest&) { return HttpResponse::json("{\"ok\":true}"); });

    std::cout << "Open http://localhost:" << port << " in your browser." << std::endl;
    return server.run();
}

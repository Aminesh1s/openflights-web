// database.cpp - Loading the OpenFlights files and answering queries.
#include "database.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <set>
#include <unordered_set>

#include "csv.hpp"

namespace {

const std::vector<std::size_t> kEmpty;

bool readLines(const std::string& path, std::vector<std::string>& lines, std::string& error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "cannot open " + path;
        return false;
    }
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) lines.push_back(line);
    }
    return true;
}

std::string joinPath(const std::string& dir, const std::string& file) {
    if (dir.empty()) return file;
    char last = dir.back();
    return (last == '/' || last == '\\') ? dir + file : dir + "/" + file;
}

}  // namespace

std::string FlightDatabase::upper(std::string s) {
    for (char& c : s) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
    return s;
}

// Great-circle distance with the haversine formula, in statute miles.
double FlightDatabase::milesBetween(const Airport& a, const Airport& b) {
    const double kEarthRadiusMiles = 3958.8;
    const double kDeg = 3.14159265358979323846 / 180.0;
    double lat1 = a.latitude * kDeg, lat2 = b.latitude * kDeg;
    double dLat = lat2 - lat1;
    double dLon = (b.longitude - a.longitude) * kDeg;
    double h = std::sin(dLat / 2) * std::sin(dLat / 2) +
               std::cos(lat1) * std::cos(lat2) * std::sin(dLon / 2) * std::sin(dLon / 2);
    return 2.0 * kEarthRadiusMiles * std::asin(std::min(1.0, std::sqrt(h)));
}

// ---------------------------------------------------------------- loading

bool FlightDatabase::load(const std::string& dir, std::string& error) {
    auto start = std::chrono::steady_clock::now();
    if (!loadAirlines(joinPath(dir, "airlines.dat"), error)) return false;
    if (!loadAirports(joinPath(dir, "airports.dat"), error)) return false;
    if (!loadRoutes(joinPath(dir, "routes.dat"), error)) return false;
    rankAirlineCodes();

    std::set<std::string> countries;
    for (const auto& ap : airports_) {
        if (!ap->country.empty()) countries.insert(ap->country);
    }
    stats_.airlines = airlines_.size();
    stats_.airports = airports_.size();
    stats_.routes = routes_.size();
    stats_.countries = countries.size();
    stats_.millis = std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - start).count();
    return true;
}

bool FlightDatabase::loadAirlines(const std::string& path, std::string& error) {
    std::vector<std::string> lines;
    if (!readLines(path, lines, error)) return false;
    for (const auto& line : lines) {
        auto f = csv::parseLine(line);
        if (f.size() < 8) continue;
        auto al = std::make_shared<Airline>();
        al->id = csv::toInt(f[0]);
        al->name = csv::nullable(f[1]);
        al->alias = csv::nullable(f[2]);
        al->iata = upper(csv::nullable(f[3]));
        al->icao = upper(csv::nullable(f[4]));
        al->callsign = csv::nullable(f[5]);
        al->country = csv::nullable(f[6]);
        al->active = csv::nullable(f[7]);
        airlines_.push_back(al);
        airlineById_[al->id] = al;
        if (al->hasIata()) airlinesByIata_[al->iata].push_back(al);
        if (!al->icao.empty() && al->icao != "N/A") {
            auto& slot = airlineByIcao_[al->icao];
            if (!slot || (!slot->isActive() && al->isActive())) slot = al;
        }
    }
    return true;
}

bool FlightDatabase::loadAirports(const std::string& path, std::string& error) {
    std::vector<std::string> lines;
    if (!readLines(path, lines, error)) return false;
    for (const auto& line : lines) {
        auto f = csv::parseLine(line);
        if (f.size() < 14) continue;
        auto ap = std::make_shared<Airport>();
        ap->id = csv::toInt(f[0]);
        ap->name = csv::nullable(f[1]);
        ap->city = csv::nullable(f[2]);
        ap->country = csv::nullable(f[3]);
        ap->iata = upper(csv::nullable(f[4]));
        ap->icao = upper(csv::nullable(f[5]));
        ap->latitude = csv::toDouble(f[6]);
        ap->longitude = csv::toDouble(f[7]);
        ap->altitude = csv::toInt(f[8], 0);
        ap->timezone = csv::nullable(f[9]);
        ap->dst = csv::nullable(f[10]);
        ap->tzDatabase = csv::nullable(f[11]);
        ap->type = csv::nullable(f[12]);
        ap->source = csv::nullable(f[13]);
        airports_.push_back(ap);
        airportById_[ap->id] = ap;
        if (ap->hasIata()) airportByIata_.emplace(ap->iata, ap);
        if (!ap->icao.empty()) airportByIcao_.emplace(ap->icao, ap);
    }
    return true;
}

std::shared_ptr<Airline> FlightDatabase::resolveAirlineByCode(const std::string& code) const {
    auto it = airlinesByIata_.find(code);
    if (it != airlinesByIata_.end() && !it->second.empty()) {
        // Prefer the airline with the most routes, then an active one.
        auto best = it->second.front();
        for (const auto& al : it->second) {
            if (al->routeCount > best->routeCount ||
                (al->routeCount == best->routeCount && al->isActive() && !best->isActive())) {
                best = al;
            }
        }
        return best;
    }
    auto icao = airlineByIcao_.find(code);
    return icao == airlineByIcao_.end() ? nullptr : icao->second;
}

std::shared_ptr<Airport> FlightDatabase::resolveAirportByCode(const std::string& code) const {
    auto it = airportByIata_.find(code);
    if (it != airportByIata_.end()) return it->second;
    auto icao = airportByIcao_.find(code);
    return icao == airportByIcao_.end() ? nullptr : icao->second;
}

bool FlightDatabase::loadRoutes(const std::string& path, std::string& error) {
    std::vector<std::string> lines;
    if (!readLines(path, lines, error)) return false;
    routes_.reserve(lines.size());

    std::vector<std::size_t> needsAirlineByCode;
    for (const auto& line : lines) {
        auto f = csv::parseLine(line);
        if (f.size() < 9) continue;
        Route r;
        r.airlineCode = upper(csv::nullable(f[0]));
        r.airlineId = csv::toInt(f[1]);
        r.sourceCode = upper(csv::nullable(f[2]));
        r.sourceId = csv::toInt(f[3]);
        r.destCode = upper(csv::nullable(f[4]));
        r.destId = csv::toInt(f[5]);
        r.codeshare = (f[6] == "Y");
        r.stops = csv::toInt(f[7], 0);
        r.equipment = csv::nullable(f[8]);

        // Link by numeric OpenFlights ID first; fall back to the code when
        // the file has \N for the ID.
        bool byId = true;
        auto a = airlineById_.find(r.airlineId);
        std::shared_ptr<Airline> airline = (a != airlineById_.end()) ? a->second : nullptr;
        auto s = airportById_.find(r.sourceId);
        std::shared_ptr<Airport> src = (s != airportById_.end()) ? s->second : nullptr;
        if (!src) { src = resolveAirportByCode(r.sourceCode); byId = false; }
        auto d = airportById_.find(r.destId);
        std::shared_ptr<Airport> dst = (d != airportById_.end()) ? d->second : nullptr;
        if (!dst) { dst = resolveAirportByCode(r.destCode); byId = false; }

        r.airline = airline;
        r.source = src;
        r.dest = dst;
        if (airline) airline->routeCount++;
        else needsAirlineByCode.push_back(routes_.size());
        if (src) src->routeCount++;
        if (dst && dst != src) dst->routeCount++;

        if (!src || !dst) stats_.routesUnresolved++;
        else if (byId && airline) stats_.routesResolvedById++;
        else stats_.routesResolvedByCode++;
        routes_.push_back(std::move(r));
    }

    // Second pass: routes whose airline ID was missing are linked by code,
    // now that route counts can break ties between airlines sharing a code.
    for (std::size_t idx : needsAirlineByCode) {
        Route& r = routes_[idx];
        auto airline = resolveAirlineByCode(r.airlineCode);
        if (airline) {
            r.airline = airline;
            airline->routeCount++;
        }
    }

    for (std::size_t i = 0; i < routes_.size(); ++i) {
        const Route& r = routes_[i];
        if (r.airline) routesByAirline_[r.airline->id].push_back(i);
        if (r.source) {
            routesByAirport_[r.source->id].push_back(i);
            outgoing_[r.source->id].push_back(i);
        }
        if (r.dest) {
            if (r.dest != r.source) routesByAirport_[r.dest->id].push_back(i);
            incoming_[r.dest->id].push_back(i);
        }
    }
    return true;
}

// Several airlines share one IATA code (often a defunct carrier and its
// successor). Rank them so the airline a user most likely means comes first.
void FlightDatabase::rankAirlineCodes() {
    for (auto& entry : airlinesByIata_) {
        auto& list = entry.second;
        std::stable_sort(list.begin(), list.end(),
                         [](const std::shared_ptr<Airline>& a, const std::shared_ptr<Airline>& b) {
                             if (a->routeCount != b->routeCount) return a->routeCount > b->routeCount;
                             if (a->isActive() != b->isActive()) return a->isActive();
                             return a->id < b->id;
                         });
    }
}

// ------------------------------------------------------- entity retrieval

std::shared_ptr<const Airline> FlightDatabase::findAirline(const std::string& iata) const {
    auto it = airlinesByIata_.find(upper(iata));
    if (it == airlinesByIata_.end() || it->second.empty()) return nullptr;
    return it->second.front();
}

std::shared_ptr<const Airport> FlightDatabase::findAirport(const std::string& iata) const {
    auto it = airportByIata_.find(upper(iata));
    return it == airportByIata_.end() ? nullptr : it->second;
}

std::vector<std::shared_ptr<const Airline>> FlightDatabase::airlinesSharingCode(
    const std::string& iata) const {
    std::vector<std::shared_ptr<const Airline>> out;
    auto it = airlinesByIata_.find(upper(iata));
    if (it != airlinesByIata_.end()) out.assign(it->second.begin(), it->second.end());
    return out;
}

const std::vector<std::size_t>& FlightDatabase::routesOfAirline(int airlineId) const {
    auto it = routesByAirline_.find(airlineId);
    return it == routesByAirline_.end() ? kEmpty : it->second;
}

const std::vector<std::size_t>& FlightDatabase::routesFromAirport(int airportId) const {
    auto it = outgoing_.find(airportId);
    return it == outgoing_.end() ? kEmpty : it->second;
}

// ------------------------------------------------ reports ordered by routes

std::vector<RouteCountRow<Airport>> FlightDatabase::airportsServedBy(const Airline& airline) const {
    std::unordered_map<int, RouteCountRow<Airport>> counts;
    for (std::size_t idx : routesOfAirline(airline.id)) {
        const Route& r = routes_[idx];
        if (r.source) {
            auto& row = counts[r.source->id];
            row.entity = r.source;
            row.routes++;
            row.departures++;
        }
        if (r.dest) {
            auto& row = counts[r.dest->id];
            row.entity = r.dest;
            if (r.dest != r.source) row.routes++;
            row.arrivals++;
        }
    }
    std::vector<RouteCountRow<Airport>> rows;
    rows.reserve(counts.size());
    for (auto& kv : counts) rows.push_back(kv.second);
    std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
        if (a.routes != b.routes) return a.routes > b.routes;
        return a.entity->iata < b.entity->iata;
    });
    return rows;
}

std::vector<RouteCountRow<Airline>> FlightDatabase::airlinesServing(const Airport& airport) const {
    std::unordered_map<int, RouteCountRow<Airline>> counts;
    auto it = routesByAirport_.find(airport.id);
    if (it != routesByAirport_.end()) {
        for (std::size_t idx : it->second) {
            const Route& r = routes_[idx];
            if (!r.airline) continue;
            auto& row = counts[r.airline->id];
            row.entity = r.airline;
            row.routes++;
            if (r.source && r.source->id == airport.id) row.departures++;
            if (r.dest && r.dest->id == airport.id) row.arrivals++;
        }
    }
    std::vector<RouteCountRow<Airline>> rows;
    rows.reserve(counts.size());
    for (auto& kv : counts) rows.push_back(kv.second);
    std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
        if (a.routes != b.routes) return a.routes > b.routes;
        if (a.entity->iata != b.entity->iata) return a.entity->iata < b.entity->iata;
        return a.entity->name < b.entity->name;
    });
    return rows;
}

// -------------------------------------------------- reports ordered by IATA

std::vector<std::shared_ptr<const Airline>> FlightDatabase::airlinesByIata() const {
    std::vector<std::shared_ptr<const Airline>> out;
    for (const auto& entry : airlinesByIata_) {   // std::map: already in IATA order
        for (const auto& al : entry.second) out.push_back(al);
    }
    return out;
}

std::vector<std::shared_ptr<const Airport>> FlightDatabase::airportsByIata() const {
    std::vector<std::shared_ptr<const Airport>> out;
    out.reserve(airportByIata_.size());
    for (const auto& entry : airportByIata_) out.push_back(entry.second);
    return out;
}

// ------------------------------------------------------------- one hop

OneHopResult FlightDatabase::oneHop(const Airport& source, const Airport& dest) const {
    OneHopResult result;
    result.source = airportById_.at(source.id);
    result.dest = airportById_.at(dest.id);
    result.directMiles = milesBetween(source, dest);

    // Index the nonstop routes that arrive at D by their origin X.
    std::unordered_map<int, std::vector<const Route*>> intoDest;
    auto in = incoming_.find(dest.id);
    if (in != incoming_.end()) {
        for (std::size_t idx : in->second) {
            const Route& r = routes_[idx];
            if (r.stops != 0 || !r.source || r.source->id == source.id) continue;
            intoDest[r.source->id].push_back(&r);
        }
    }

    std::unordered_map<int, HopHub> hubs;
    std::unordered_map<int, std::unordered_set<const Route*>> secondLegsSeen;
    for (std::size_t idx : routesFromAirport(source.id)) {
        const Route& first = routes_[idx];
        if (!first.dest || first.stops != 0) continue;
        if (first.dest->id == dest.id) {
            result.directRoutes.push_back(&first);
            continue;
        }
        auto match = intoDest.find(first.dest->id);
        if (match == intoDest.end()) continue;

        const Airport& via = *first.dest;
        double leg1 = milesBetween(source, via);
        double leg2 = milesBetween(via, dest);
        HopHub& hub = hubs[via.id];
        hub.airport = first.dest;
        hub.totalMiles = leg1 + leg2;
        hub.inboundRoutes++;
        for (const Route* second : match->second) {
            result.pairs.push_back(HopPair{&first, second, leg1, leg2});
            hub.pairs++;
            if (secondLegsSeen[via.id].insert(second).second) hub.outboundRoutes++;
        }
    }

    std::sort(result.pairs.begin(), result.pairs.end(), [](const HopPair& a, const HopPair& b) {
        if (a.totalMiles() != b.totalMiles()) return a.totalMiles() < b.totalMiles();
        if (a.first->airlineCode != b.first->airlineCode) return a.first->airlineCode < b.first->airlineCode;
        return a.second->airlineCode < b.second->airlineCode;
    });

    for (auto& kv : hubs) result.hubs.push_back(kv.second);
    std::sort(result.hubs.begin(), result.hubs.end(), [](const HopHub& a, const HopHub& b) {
        if (a.routes() != b.routes()) return a.routes() > b.routes();
        return a.totalMiles < b.totalMiles;
    });
    return result;
}

// ----------------------------------------------------------- search & tops

namespace {
int matchScore(const std::string& q, const std::string& code, const std::string& code2,
               const std::string& name, const std::string& city) {
    if (!code.empty() && code == q) return 0;
    if (!code2.empty() && code2 == q) return 1;
    if (!code.empty() && code.compare(0, q.size(), q) == 0) return 2;
    std::string n = FlightDatabase::upper(name), c = FlightDatabase::upper(city);
    if (c.compare(0, q.size(), q) == 0 || n.compare(0, q.size(), q) == 0) return 3;
    if (n.find(q) != std::string::npos || c.find(q) != std::string::npos) return 4;
    return -1;
}
}  // namespace

std::vector<std::shared_ptr<const Airport>> FlightDatabase::searchAirports(const std::string& query,
                                                                          std::size_t limit) const {
    std::string q = upper(query);
    std::vector<std::pair<int, std::shared_ptr<const Airport>>> hits;
    if (q.empty()) return {};
    for (const auto& ap : airports_) {
        if (!ap->hasIata()) continue;
        int s = matchScore(q, ap->iata, ap->icao, ap->name, ap->city);
        if (s >= 0) hits.emplace_back(s, ap);
    }
    std::sort(hits.begin(), hits.end(), [](const auto& a, const auto& b) {
        if (a.first != b.first) return a.first < b.first;
        return a.second->routeCount > b.second->routeCount;
    });
    std::vector<std::shared_ptr<const Airport>> out;
    for (std::size_t i = 0; i < hits.size() && i < limit; ++i) out.push_back(hits[i].second);
    return out;
}

std::vector<std::shared_ptr<const Airline>> FlightDatabase::searchAirlines(const std::string& query,
                                                                          std::size_t limit) const {
    std::string q = upper(query);
    std::vector<std::pair<int, std::shared_ptr<const Airline>>> hits;
    if (q.empty()) return {};
    for (const auto& al : airlines_) {
        if (!al->hasIata()) continue;
        int s = matchScore(q, al->iata, al->icao, al->name, al->country);
        if (s >= 0) hits.emplace_back(s, al);
    }
    std::sort(hits.begin(), hits.end(), [](const auto& a, const auto& b) {
        if (a.first != b.first) return a.first < b.first;
        return a.second->routeCount > b.second->routeCount;
    });
    std::vector<std::shared_ptr<const Airline>> out;
    for (std::size_t i = 0; i < hits.size() && i < limit; ++i) out.push_back(hits[i].second);
    return out;
}

std::vector<std::shared_ptr<const Airport>> FlightDatabase::topAirports(std::size_t n) const {
    std::vector<std::shared_ptr<const Airport>> out(airports_.begin(), airports_.end());
    std::partial_sort(out.begin(), out.begin() + std::min(n, out.size()), out.end(),
                      [](const auto& a, const auto& b) { return a->routeCount > b->routeCount; });
    out.resize(std::min(n, out.size()));
    return out;
}

std::vector<std::shared_ptr<const Airline>> FlightDatabase::topAirlines(std::size_t n) const {
    std::vector<std::shared_ptr<const Airline>> out(airlines_.begin(), airlines_.end());
    std::partial_sort(out.begin(), out.begin() + std::min(n, out.size()), out.end(),
                      [](const auto& a, const auto& b) { return a->routeCount > b->routeCount; });
    out.resize(std::min(n, out.size()));
    return out;
}

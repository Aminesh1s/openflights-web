// database.hpp - In-memory OpenFlights database: collections, indexes and the
// queries behind every report the website offers.
//
// Collections (see DATA_STRUCTURES.md for the full write-up):
//   Airlines : std::vector<std::shared_ptr<Airline>>                 (master list)
//              std::unordered_map<int, std::shared_ptr<Airline>>     (by OpenFlights ID)
//              std::map<std::string, std::vector<std::shared_ptr<Airline>>> (by IATA, sorted)
//   Airports : std::vector<std::shared_ptr<Airport>>                 (master list)
//              std::unordered_map<int, std::shared_ptr<Airport>>     (by OpenFlights ID)
//              std::map<std::string, std::shared_ptr<Airport>>       (by IATA, sorted)
//   Routes   : std::vector<Route>                                    (master list)
//              std::unordered_map<int, std::vector<std::size_t>>     (adjacency indexes)
#pragma once

#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "models.hpp"

// One row of an "ordered by # routes" report.
template <typename Entity>
struct RouteCountRow {
    std::shared_ptr<const Entity> entity;
    int routes = 0;
    int departures = 0;  // routes leaving the airport (or flown from it)
    int arrivals = 0;    // routes arriving at the airport
};

// One connection S -> X -> D found by the one-hop search.
struct HopPair {
    const Route* first = nullptr;   // S -> X
    const Route* second = nullptr;  // X -> D
    double leg1Miles = 0.0;
    double leg2Miles = 0.0;
    double totalMiles() const { return leg1Miles + leg2Miles; }
};

// Summary of one intermediate airport X for the one-hop report.
struct HopHub {
    std::shared_ptr<const Airport> airport;
    int inboundRoutes = 0;    // S -> X routes
    int outboundRoutes = 0;   // X -> D routes
    int pairs = 0;            // inbound * outbound
    double totalMiles = 0.0;
    int routes() const { return inboundRoutes + outboundRoutes; }
};

struct OneHopResult {
    std::shared_ptr<const Airport> source, dest;
    double directMiles = 0.0;
    std::vector<const Route*> directRoutes;  // nonstop S -> D, for context
    std::vector<HopPair> pairs;              // ordered by total air miles
    std::vector<HopHub> hubs;                // ordered by # routes, descending
};

struct LoadStats {
    std::size_t airlines = 0, airports = 0, routes = 0;
    std::size_t routesResolvedById = 0, routesResolvedByCode = 0, routesUnresolved = 0;
    std::size_t countries = 0;
    double millis = 0.0;
};

class FlightDatabase {
public:
    // Loads airlines.dat, airports.dat and routes.dat from `dir`.
    bool load(const std::string& dir, std::string& error);

    const LoadStats& stats() const { return stats_; }

    // ---- 1. Individual entity retrieval ----
    std::shared_ptr<const Airline> findAirline(const std::string& iata) const;
    std::shared_ptr<const Airport> findAirport(const std::string& iata) const;
    // Every airline that carries this IATA code (the code is not unique).
    std::vector<std::shared_ptr<const Airline>> airlinesSharingCode(const std::string& iata) const;

    // ---- 2.1 Reports ordered by # routes ----
    std::vector<RouteCountRow<Airport>> airportsServedBy(const Airline& airline) const;
    std::vector<RouteCountRow<Airline>> airlinesServing(const Airport& airport) const;
    const std::vector<std::size_t>& routesOfAirline(int airlineId) const;
    const std::vector<std::size_t>& routesFromAirport(int airportId) const;

    // ---- 2.2 Reports ordered by IATA code ----
    std::vector<std::shared_ptr<const Airline>> airlinesByIata() const;
    std::vector<std::shared_ptr<const Airport>> airportsByIata() const;

    // ---- Additional: one-hop search over the route graph ----
    OneHopResult oneHop(const Airport& source, const Airport& dest) const;

    // ---- Helpers for the front end ----
    std::vector<std::shared_ptr<const Airport>> searchAirports(const std::string& q, std::size_t limit) const;
    std::vector<std::shared_ptr<const Airline>> searchAirlines(const std::string& q, std::size_t limit) const;
    std::vector<std::shared_ptr<const Airport>> topAirports(std::size_t n) const;
    std::vector<std::shared_ptr<const Airline>> topAirlines(std::size_t n) const;
    const std::vector<std::shared_ptr<Airport>>& airports() const { return airports_; }
    const std::vector<Route>& routes() const { return routes_; }

    static double milesBetween(const Airport& a, const Airport& b);
    static std::string upper(std::string s);

private:
    bool loadAirlines(const std::string& path, std::string& error);
    bool loadAirports(const std::string& path, std::string& error);
    bool loadRoutes(const std::string& path, std::string& error);
    std::shared_ptr<Airline> resolveAirlineByCode(const std::string& code) const;
    std::shared_ptr<Airport> resolveAirportByCode(const std::string& code) const;
    void rankAirlineCodes();

    // Airlines
    std::vector<std::shared_ptr<Airline>> airlines_;
    std::unordered_map<int, std::shared_ptr<Airline>> airlineById_;
    std::map<std::string, std::vector<std::shared_ptr<Airline>>> airlinesByIata_;
    std::unordered_map<std::string, std::shared_ptr<Airline>> airlineByIcao_;

    // Airports
    std::vector<std::shared_ptr<Airport>> airports_;
    std::unordered_map<int, std::shared_ptr<Airport>> airportById_;
    std::map<std::string, std::shared_ptr<Airport>> airportByIata_;
    std::unordered_map<std::string, std::shared_ptr<Airport>> airportByIcao_;

    // Routes + graph indexes (values are positions in routes_)
    std::vector<Route> routes_;
    std::unordered_map<int, std::vector<std::size_t>> routesByAirline_;
    std::unordered_map<int, std::vector<std::size_t>> routesByAirport_;  // either end
    std::unordered_map<int, std::vector<std::size_t>> outgoing_;         // by source airport
    std::unordered_map<int, std::vector<std::size_t>> incoming_;         // by destination airport

    LoadStats stats_;
};

// models.hpp - Entity definitions for the OpenFlights Air Travel Database.
//
// Each entity mirrors one row of the OpenFlights .dat files
// (https://openflights.org/data.php). Missing values ("\N" in the files) are
// stored as empty strings so that every element of an entity can always be
// returned to the browser.
#pragma once

#include <memory>
#include <string>

// airlines.dat: ID, Name, Alias, IATA, ICAO, Callsign, Country, Active
struct Airline {
    int id = 0;                 // OpenFlights Airline ID (the internal "index")
    std::string name;
    std::string alias;
    std::string iata;           // 2-character code that site users search by
    std::string icao;           // 3-character code
    std::string callsign;
    std::string country;
    std::string active;         // "Y" or "N"
    int routeCount = 0;         // derived: number of routes flown by this airline

    bool hasIata() const { return !iata.empty() && iata != "-"; }
    bool isActive() const { return active == "Y"; }
};

// airports.dat: ID, Name, City, Country, IATA, ICAO, Latitude, Longitude,
//               Altitude, Timezone, DST, Tz database, Type, Source
struct Airport {
    int id = 0;                 // OpenFlights Airport ID (the internal "index")
    std::string name;
    std::string city;
    std::string country;
    std::string iata;           // 3-character code that site users search by
    std::string icao;           // 4-character code
    double latitude = 0.0;      // decimal degrees, negative = South
    double longitude = 0.0;     // decimal degrees, negative = West
    int altitude = 0;           // feet
    std::string timezone;       // hours offset from UTC (may be fractional)
    std::string dst;            // E, A, S, O, Z, N or U
    std::string tzDatabase;     // Olson tz name, e.g. "America/Los_Angeles"
    std::string type;           // "airport", "station", ...
    std::string source;         // "OurAirports", ...
    int routeCount = 0;         // derived: number of routes touching this airport

    bool hasIata() const { return !iata.empty(); }
};

// routes.dat: Airline, Airline ID, Source airport, Source airport ID,
//             Destination airport, Destination airport ID, Codeshare, Stops,
//             Equipment
//
// A route is directional (source -> destination) and is flown by one airline.
// It keeps the numeric OpenFlights IDs exactly as they appear in the file, and
// it also holds smart pointers to the resolved entities so that reports and
// graph searches never have to look the IDs up again.
struct Route {
    std::string airlineCode;    // IATA or ICAO code as written in the file
    int airlineId = -1;         // -1 when the file has "\N"
    std::string sourceCode;
    int sourceId = -1;
    std::string destCode;
    int destId = -1;
    bool codeshare = false;
    int stops = 0;
    std::string equipment;      // space-separated aircraft type codes

    std::shared_ptr<const Airline> airline;  // resolved link (may be null)
    std::shared_ptr<const Airport> source;   // resolved link (may be null)
    std::shared_ptr<const Airport> dest;     // resolved link (may be null)

    bool resolved() const { return source && dest; }
};

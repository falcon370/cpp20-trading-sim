#include "sim/events.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <sstream>
#include <stdexcept>

using Catch::Matchers::ContainsSubstring;

TEST_CASE("EventReader parses valid Add, Cancel, Trade lines with optional header", "[events]") {
    std::istringstream ss(
        "ts,kind,sym,id,side,price,qty\n"
        "# comment line\n"
        "\n"
        "1000,A,AAPL,17,B,10050,100\n"
        "1200,C,AAPL,17,B,0,0\r\n"
        "1500,T,MSFT,0,S,25000,50\n");

    sim::SymbolTable syms;
    sim::EventReader reader(ss, syms);

    const auto e1 = reader.next();
    REQUIRE(e1.has_value());
    REQUIRE(e1->ts == 1000);
    REQUIRE(e1->kind == sim::MarketEvent::Kind::Add);
    REQUIRE(syms.name(e1->sym) == "AAPL");
    REQUIRE(e1->id == 17);
    REQUIRE(e1->side == sim::Side::Buy);
    REQUIRE(e1->price == 10050);
    REQUIRE(e1->qty == 100);

    const auto e2 = reader.next();
    REQUIRE(e2.has_value());
    REQUIRE(e2->ts == 1200);
    REQUIRE(e2->kind == sim::MarketEvent::Kind::Cancel);
    REQUIRE(e2->id == 17);
    REQUIRE(e2->price == 0);
    REQUIRE(e2->qty == 0);

    const auto e3 = reader.next();
    REQUIRE(e3.has_value());
    REQUIRE(e3->ts == 1500);
    REQUIRE(e3->kind == sim::MarketEvent::Kind::Trade);
    REQUIRE(syms.name(e3->sym) == "MSFT");
    REQUIRE(e3->side == sim::Side::Sell);
    REQUIRE(e3->price == 25000);
    REQUIRE(e3->qty == 50);

    REQUIRE_FALSE(reader.next().has_value());
}

TEST_CASE("EventReader throws with exact line number on malformed input", "[events]") {
    SECTION("Unknown event kind") {
        std::istringstream ss("ts,kind,sym,id,side,price,qty\n1000,X,AAPL,1,B,100,10\n");
        sim::SymbolTable syms;
        sim::EventReader reader(ss, syms);
        REQUIRE_THROWS_WITH(reader.next(), ContainsSubstring("line 2"));
    }

    SECTION("Negative quantity on Add") {
        std::istringstream ss("1000,A,AAPL,1,B,100,10\n2000,A,AAPL,2,B,100,-5\n");
        sim::SymbolTable syms;
        sim::EventReader reader(ss, syms);
        REQUIRE(reader.next().has_value());
        REQUIRE_THROWS_WITH(reader.next(), ContainsSubstring("line 2"));
    }

    SECTION("Missing fields") {
        std::istringstream ss("1000,A,AAPL,1,B,100\n");
        sim::SymbolTable syms;
        sim::EventReader reader(ss, syms);
        REQUIRE_THROWS_WITH(reader.next(), ContainsSubstring("line 1"));
    }

    SECTION("Non-monotone timestamp") {
        std::istringstream ss(
            "1000,A,AAPL,1,B,100,10\n"
            "1500,A,AAPL,2,S,101,10\n"
            "1400,C,AAPL,1,B,0,0\n");
        sim::SymbolTable syms;
        sim::EventReader reader(ss, syms);
        REQUIRE(reader.next().has_value());
        REQUIRE(reader.next().has_value());
        REQUIRE_THROWS_WITH(reader.next(), ContainsSubstring("line 3"));
    }

    SECTION("Invalid side") {
        std::istringstream ss("1000,A,AAPL,1,Q,100,10\n");
        sim::SymbolTable syms;
        sim::EventReader reader(ss, syms);
        REQUIRE_THROWS_WITH(reader.next(), ContainsSubstring("line 1"));
    }
}

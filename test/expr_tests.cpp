/* MIT License
 *
 * Copyright (c) 2026 Asger Gitz-Johansen
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */
#include "generic-driver.h"
#include "driver/evaluator.h"
#include "symbol_table.h"
#include "ast-factory.h"
#include "expr-lang/language-builder.h"
#include "expr-parser.hpp"
#include "expr-scanner.hpp"
#include <catch2/catch_test_macros.hpp>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace {
    // The parser reports its errors on the standard error, which this captures while it lives
    class cerr_capture {
    public:
        cerr_capture() : previous{std::cerr.rdbuf(captured.rdbuf())} {}
        ~cerr_capture() { std::cerr.rdbuf(previous); }
        auto str() const -> std::string { return captured.str(); }
    private:
        std::ostringstream captured{};
        std::streambuf* previous;
    };

    using symbols_t = std::initializer_list<std::pair<const std::string, expr::symbol_value_t>>;

    auto table_of(symbols_t symbols) -> expr::symbol_table_t {
        expr::symbol_table_t result{};
        result.insert(symbols.begin(), symbols.end());
        return result;
    }

    // The value of an expression
    auto evaluate(const std::string& expression, symbols_t symbols = {}) -> expr::symbol_value_t {
        expr::generic_driver driver{};
        {
            cerr_capture errors{};
            INFO(expression);
            try {
                driver.parse_expressions(expression);
            } catch(const std::logic_error&) {
                FAIL(expression << ": " << errors.str());
            }
        }
        return driver.get_expression_value(table_of(symbols));
    }

    auto evaluate_int(const std::string& expression, symbols_t symbols = {}) -> int {
        auto value = evaluate(expression, symbols);
        INFO(expression);
        REQUIRE(std::holds_alternative<int>(value));
        return std::get<int>(value);
    }

    auto evaluate_bool(const std::string& expression, symbols_t symbols = {}) -> bool {
        auto value = evaluate(expression, symbols);
        INFO(expression);
        REQUIRE(std::holds_alternative<bool>(value));
        return std::get<bool>(value);
    }

    // The declarations of a text, with their access modifiers and type names
    auto declarations_of(const std::string& text) -> expr::declaration_tree_builder::result_t {
        std::istringstream iss{text};
        expr::ast_factory factory{};
        expr::declaration_tree_builder builder{};
        expr::scanner sc{iss, std::cerr, &factory};
        expr::parser_args pa{text, &sc, &factory, &builder};
        expr::parser p{pa};
        cerr_capture errors{};
        INFO(text);
        if(p.parse() != 0)
            FAIL(text << ": " << errors.str());
        return builder.build();
    }

    // What the parser reports about a text that it cannot parse (empty if it can)
    auto errors_of(const std::string& text) -> std::string {
        expr::generic_driver driver{};
        cerr_capture errors{};
        try {
            driver.parse_expressions(text);
        } catch(const std::logic_error&) {
            auto reported = errors.str();
            return reported.empty() ? "unable to parse" : reported;
        }
        return {};
    }
}

TEST_CASE("expressions are evaluated") {
    CHECK(evaluate_int("1 + 2") == 3);
    CHECK(evaluate_int("7 - 2 - 1") == 4);
    CHECK(evaluate_int("x * 2", {{"x", 21}}) == 42);
    CHECK(evaluate_int("(1 + 2) * 3") == 9);
    CHECK(evaluate_int("-3 + 1") == -2);
    CHECK(evaluate_bool("x > 3", {{"x", 4}}));
    CHECK(evaluate_bool("!(a && b)", {{"a", true}, {"b", false}}));
    CHECK(evaluate_bool("x == 1 && y == 2", {{"x", 1}, {"y", 2}}));
}

TEST_CASE("declarations are evaluated") {
    expr::generic_driver driver{};
    driver.parse_expressions("x := 1 + 2; y := x > 2");
    auto symbols = driver.get_symbol_table(table_of({{"x", 3}}));
    CHECK(std::get<int>(symbols.at("x")) == 3);
    CHECK(std::get<bool>(symbols.at("y")));
}

TEST_CASE("clocks declared with an integer advance just like clock literals") {
    expr::generic_driver driver{};
    auto symbols = driver.parse_symbol_table("public clock x := 0; public clock y := 0_ms; timer z := 1 + 2");
    symbols.delay(5);
    CHECK(std::get<expr::clock_t>(symbols.at("x")).time_units == 5);
    CHECK(std::get<expr::clock_t>(symbols.at("y")).time_units == 5);
    CHECK(std::get<expr::clock_t>(symbols.at("z")).time_units == 8);
}

TEST_CASE("declaration types apply after evaluating the right-hand side in the current environment") {
    expr::generic_driver driver{};
    driver.parse_expressions("extern clock x := start");
    CHECK_THROWS_AS(driver.get_symbol_table(table_of({{"start", false}})), std::domain_error);
    driver.parse_expressions("double y := start / 2; auto a := start; var b := 4_ms; c := true");
    auto symbols = driver.get_symbol_table(table_of({{"start", 5}}));
    CHECK(std::get<expr::clock_t>(symbols.at("x")).time_units == 5);
    CHECK(std::get<float>(symbols.at("y")) == 2.0f);
    CHECK(std::get<int>(symbols.at("a")) == 5);
    CHECK(std::get<expr::clock_t>(symbols.at("b")).time_units == 4);
    CHECK(std::get<bool>(symbols.at("c")));

    driver.parse_expressions("x := \"changed\"");
    symbols = driver.get_symbol_table(table_of({{"start", 6}}));
    CHECK(std::get<std::string>(symbols.at("x")) == "changed");
    CHECK(std::get<float>(symbols.at("y")) == 3.0f);
}

TEST_CASE("explicit types reject incompatible values at evaluation time") {
    for(const auto* text : {"clock x := \"test\"", "clock x := -1", "timer x := 1.5", "bool x := 1",
                            "string x := false", "int x := 1.5", "long x := true", "float x := \"2\""}) {
        INFO(text);
        expr::generic_driver driver{};
        CHECK_THROWS_AS(driver.parse_symbol_table(text), std::domain_error);
        driver.parse_expressions(text);
        CHECK_THROWS_AS(driver.get_symbol_table({}), std::domain_error);
    }
}

TEST_CASE("declaration trees retain their types when evaluated directly") {
    auto result = declarations_of("float x := 2; bool y := 2 > 1; long z := 3L; string s := \"ok\"; clock bad := false");
    expr::evaluator e{{}, expr::symbol_operator{}};
    CHECK(std::get<float>(e.evaluate(result.declarations.at("x").tree)) == 2.0f);
    CHECK(std::get<bool>(e.evaluate(result.declarations.at("y").tree)));
    CHECK(std::get<int>(e.evaluate(result.declarations.at("z").tree)) == 3);
    CHECK(std::get<std::string>(e.evaluate(result.declarations.at("s").tree)) == "ok");
    CHECK_THROWS_AS(e.evaluate(result.declarations.at("bad").tree), std::domain_error);

    expr::declaration_tree_builder builder{};
    auto literal = expr::ast_factory{}.build_literal(7);
    builder.add_declaration("t", literal, expr::symbol_type_name_t::_clock);
    CHECK(std::get<expr::clock_t>(e.evaluate(builder.build().declarations.at("t").tree)).time_units == 7);
    CHECK(std::get<int>(e.evaluate(literal)) == 7);
}

TEST_CASE("the parser reports texts that are not expressions") {
    for(const auto* text : {"1 +", "(1", "1 $ 2", "x := "}) {
        INFO(text);
        CHECK_FALSE(errors_of(text).empty());
    }
}

TEST_CASE("dividing by zero is an error") {
    CHECK_THROWS_AS(evaluate("1 / 0"), std::domain_error);
    CHECK_THROWS_AS(evaluate("x / y", {{"x", 1}, {"y", 0}}), std::domain_error);
}

TEST_CASE("multiplication, division and remainders bind tighter than addition and subtraction") {
    CHECK(evaluate_int("1 + 2 * 3") == 7);
    CHECK(evaluate_int("2 * 3 + 1") == 7);
    CHECK(evaluate_int("10 - 6 / 2") == 7);
    CHECK(evaluate_int("1 + 7 % 4") == 4);
    CHECK(evaluate_int("8 / 2 * 2") == 8);
    CHECK(evaluate_int("10 - 2 - 3") == 5);
    CHECK(evaluate_bool("1 + 2 * 3 == 7"));
    expr::generic_driver driver{};
    driver.parse_expressions("x := 1 + 2 * 3");
    CHECK(std::get<int>(driver.get_symbol_table({}).at("x")) == 7);
}

TEST_CASE("powers bind tighter than multiplication and are taken from right to left") {
    CHECK(evaluate_int("2 * 3 ^ 2") == 18);
    CHECK(evaluate_int("2 ^ 3 * 2") == 16);
    CHECK(evaluate_int("2 ^ 3 ^ 2") == 512);
    CHECK(evaluate_int("1 + 2 ^ 2") == 5);
}

TEST_CASE("implications bind the loosest and are taken from right to left") {
    CHECK(evaluate_bool("x == 1 => y == 2", {{"x", 1}, {"y", 2}}));
    CHECK_FALSE(evaluate_bool("x == 1 => y == 2", {{"x", 1}, {"y", 3}}));
    CHECK(evaluate_bool("x == 1 => y == 2", {{"x", 0}, {"y", 3}}));
    CHECK(evaluate_bool("a && b => c", {{"a", false}, {"b", false}, {"c", false}}));
    CHECK_FALSE(evaluate_bool("a || b => c", {{"a", true}, {"b", true}, {"c", false}}));
    CHECK(evaluate_bool("a => b => c", {{"a", false}, {"b", false}, {"c", false}}));
    CHECK(evaluate_bool("!a => b", {{"a", true}, {"b", false}}));
}

TEST_CASE("comparisons bind tighter than equalities") {
    CHECK(evaluate_bool("x > 0 == y > 0", {{"x", 1}, {"y", 2}}));
    CHECK_FALSE(evaluate_bool("x > 0 != y > 0", {{"x", 1}, {"y", 2}}));
    CHECK(evaluate_bool("true == 1 < 2"));
    CHECK(evaluate_bool("1 <= 2 == 3 >= 4 == false"));
}

TEST_CASE("the scanner reports integers that do not fit in an int") {
    CHECK(evaluate_int("2147483647") == std::numeric_limits<int>::max());
    CHECK(evaluate_int("-2147483647") == -std::numeric_limits<int>::max());
    CHECK(evaluate_int("10L") == 10);
    for(const auto* text : {"x == 2147483648", "x == -2147483649", "x := 99999999999", "99999999999999999999999"}) {
        INFO(text);
        CHECK(errors_of(text).find("integer out of range") != std::string::npos);
    }
}

TEST_CASE("the parser reports clock values that do not fit in an int") {
    auto value = evaluate("5_ms");
    REQUIRE(std::holds_alternative<expr::clock_t>(value));
    CHECK(std::get<expr::clock_t>(value).time_units == 5);
    for(const auto* text : {"c == 2147483648_ms", "c := 99999999999999999999999_ms"}) {
        INFO(text);
        CHECK(errors_of(text).find("clock value out of range") != std::string::npos);
    }
}

TEST_CASE("taking a remainder of a division by zero is an error") {
    CHECK(evaluate_int("7 % 3") == 1);
    CHECK_THROWS_AS(evaluate("1 % 0"), std::domain_error);
    CHECK_THROWS_AS(evaluate("x % y", {{"x", 1}, {"y", 0}}), std::domain_error);
    CHECK_THROWS_AS(evaluate("x % -1", {{"x", std::numeric_limits<int>::min()}}), std::domain_error);
    CHECK_THROWS_AS(evaluate("5_ms % 0"), std::domain_error);
    CHECK_THROWS_AS(evaluate("5_ms % 0_ms"), std::domain_error);
    CHECK_THROWS_AS(evaluate("5 % 0_ms"), std::domain_error);
}

TEST_CASE("declarations have access modifiers") {
    using expr::symbol_access_modifier_t;
    auto result = declarations_of("a := 1; public b := 2; private int c := 3; protected d := 4; extern bool e := true; Extern f := 5");
    REQUIRE(result.declarations.size() == 6);
    CHECK(result.declarations.at("a").access_modifier == symbol_access_modifier_t::_private);
    CHECK(result.declarations.at("b").access_modifier == symbol_access_modifier_t::_public);
    CHECK(result.declarations.at("c").access_modifier == symbol_access_modifier_t::_private);
    CHECK(result.declarations.at("c").type_name == expr::symbol_type_name_t::_int);
    CHECK(result.declarations.at("d").access_modifier == symbol_access_modifier_t::_protected);
    CHECK(result.declarations.at("e").access_modifier == symbol_access_modifier_t::_extern);
    CHECK(result.declarations.at("e").type_name == expr::symbol_type_name_t::_bool);
    CHECK(result.declarations.at("f").access_modifier == symbol_access_modifier_t::_extern);
    CHECK(expr::stoaccmod("extern") == symbol_access_modifier_t::_extern);
    std::ostringstream printed{};
    printed << symbol_access_modifier_t::_extern;
    CHECK(printed.str() == "symbol_access_modifier_t::_extern");
}

TEST_CASE("access modifiers are keywords only on their own") {
    auto result = declarations_of("externals := 1; extern.x := 2; public_x := 3");
    CHECK(result.declarations.at("externals").access_modifier == expr::symbol_access_modifier_t::_private);
    CHECK(result.declarations.at("extern.x").access_modifier == expr::symbol_access_modifier_t::_private);
    CHECK(result.declarations.at("public_x").access_modifier == expr::symbol_access_modifier_t::_private);
    CHECK(evaluate_int("externals + 1", {{"externals", 1}}) == 2);
    CHECK_FALSE(errors_of("extern public x := 1").empty());
    CHECK_FALSE(errors_of("extern := 1").empty());
}

#pragma once
// Minimal test harness (hearth-style: no framework). TEST registers, CHECK records failures.
#include <cmath>
#include <kiln/Function.h>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <string>
#include <type_traits>
#include <vector>

#include <unistd.h>

namespace kiln::test {
    // A CHECK_EQ operand, when it prints as a number.
    template<typename T> void PrintOperand(const T& v) {
        if constexpr (std::is_same_v<T, bool>) std::printf("%s", v ? "true" : "false");
        else if constexpr (std::is_integral_v<T> || std::is_enum_v<T>) std::printf("%lld", (long long)v);
        else if constexpr (std::is_floating_point_v<T>) std::printf("%.9g", double(v));
        else std::printf("?");
    }
    template<typename A, typename B> void PrintOperands(const A& a, const B& b) {
        constexpr bool printable = (std::is_arithmetic_v<A> || std::is_enum_v<A>) && (std::is_arithmetic_v<B> || std::is_enum_v<B>);
        if constexpr (printable) { std::printf(" ("); PrintOperand(a); std::printf(" vs "); PrintOperand(b); std::printf(")"); }
        else if constexpr (std::is_same_v<A, std::string> && std::is_same_v<B, std::string>) std::printf("\n    is: %s", a.c_str());
    }


    // Folders made by MakeTempDir, removed with their contents when the test binary exits.
    struct TempDirs {
        std::vector<std::string> dirs;
        ~TempDirs() {
            for (const auto& d : dirs) {
                std::error_code ec;
                std::filesystem::remove_all(d, ec);
            }
        }
    };
    inline TempDirs& CreatedTempDirs() { static TempDirs t; return t; }

    // A new folder for a test's files: under $TMPDIR (adb shell sets it; Android before 15 has no
    // /tmp), else /tmp. Empty if it cannot be made. Removed when the test binary exits.
    inline std::string MakeTempDir(const char* prefix) {
        const char* base = std::getenv("TMPDIR");
        std::string tmpl = std::string(base && *base ? base : "/tmp") + "/" + prefix + "XXXXXX";
        std::vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back('\0');
        if (!mkdtemp(buf.data())) return {};
        std::string dir(buf.data());
        CreatedTempDirs().dirs.push_back(dir);
        return dir;
    }
    struct Case { const char* name; kiln::Function<void()> fn; };
    inline std::vector<Case>& Cases() { static std::vector<Case> c; return c; }
    inline int& Failures() { static int f = 0; return f; }
    inline int& Checks() { static int c = 0; return c; }
    struct Register { Register(const char* n, kiln::Function<void()> f) { Cases().push_back({ n, std::move(f) }); } };
}

#define KILN_CAT2(a, b) a##b
#define KILN_CAT(a, b) KILN_CAT2(a, b)
#define TEST(name) static void name(); static ::kiln::test::Register KILN_CAT(reg_, name)(#name, name); static void name()
#define CHECK(cond) do { ++::kiln::test::Checks(); if (!(cond)) { ++::kiln::test::Failures(); \
    std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define CHECK_EQ(a, b) do { ++::kiln::test::Checks(); auto _a = (a); auto _b = (b); if (!(_a == _b)) { \
    ++::kiln::test::Failures(); std::printf("  FAIL %s:%d: %s == %s", __FILE__, __LINE__, #a, #b); ::kiln::test::PrintOperands(_a, _b); std::printf("\n"); } } while (0)
#define CHECK_THROWS(expr) do { ++::kiln::test::Checks(); bool _threw = false; try { (void)(expr); } catch (...) { _threw = true; } \
    if (!_threw) { ++::kiln::test::Failures(); std::printf("  FAIL %s:%d: %s throws\n", __FILE__, __LINE__, #expr); } } while (0)
#define CHECK_NEAR(a, b, eps) do { ++::kiln::test::Checks(); const double _a = double(a), _b = double(b); \
    if (!(std::fabs(_a - _b) <= double(eps))) { ++::kiln::test::Failures(); \
    std::printf("  FAIL %s:%d: %s (%g) near %s (%g)\n", __FILE__, __LINE__, #a, _a, #b, _b); } } while (0)

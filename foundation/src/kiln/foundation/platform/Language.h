#pragma once

// Text, numbers and dates in the user's language, for languages other than C++ (kiln_platform.h,
// kpp::platform, kiln::platform). C++ apps use text/Locale.h, text/LocaleFormat.h, text/CaseMapping.h and
// text/DateFormat.h. A language is a tag such as "en-US"; an empty one is the user's.

#include "kiln/Internal.h"
#include "kiln/text/DateFormat.h"
#include "kiln/text/Locale.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace kiln::foundation::platform {

    // --- Languages ------------------------------------------------------------------------------------

    class Language {
    public:
        explicit Language(text::Locale l) : m_L(std::move(l)) {}
        std::string Tag() const { return m_L.ToLanguageTag(); }       // "zh-Hans-CN"
        std::string Code() const { return m_L.Language(); }           // "zh"
        std::string Script() const { return m_L.Script(); }           // "Hans", or empty
        std::string Region() const { return m_L.Region(); }           // "CN", or empty
    private:
        text::Locale m_L;
    };
    Language LanguageOf(const std::string& tag = {});
    // Which of these the user would most like to read: its place in the list, or -1.
    int BestLanguage(const std::vector<std::string>& tags);
    // Whether who asked for the one can read the other: the same language in the same script.
    bool IsSameLanguage(const std::string& tag, const std::string& other);

    // --- Texts and numbers ------------------------------------------------------------------------------

    std::string UpperCase(const std::string& text, const std::string& language = {});
    std::string LowerCase(const std::string& text, const std::string& language = {});
    // The first letter only.
    std::string Capitalize(const std::string& text, const std::string& language = {});
    std::string Decapitalize(const std::string& text, const std::string& language = {});
    // With its separators: 1,234,567.
    std::string FormatNumber(std::int64_t number, const std::string& language = {});
    std::string FormatReal(double number, int decimals = 2, const std::string& language = {});
    std::string DecimalSeparator(const std::string& language = {});
    std::string GroupingSeparator(const std::string& language = {});

    // --- Dates ------------------------------------------------------------------------------------------
    // Days are milliseconds since 1970 in UTC, as the date pickers give them.

    // What to show, not in which order: "yMMMd", "MMMMEEEEd" (Unicode's skeletons).
    std::string FormatDate(std::int64_t millis, const std::string& skeleton = "yMMMd", const std::string& language = {});
    // In this order: "dd/MM/yyyy".
    std::string FormatDateAs(std::int64_t millis, const std::string& pattern, const std::string& language = {});
    // Nothing when the text is no such date.
    std::optional<std::int64_t> ParseDate(const std::string& text, const std::string& pattern, const std::string& language = {});
    // The language's own short pattern: "M/d/yy".
    std::string ShortDatePattern(const std::string& language = {});
    // Monday 1 to Sunday 7.
    int FirstDayOfWeek(const std::string& language = {});
    // Monday first: "Monday", or "M" when `narrow`.
    std::vector<std::string> WeekdayNames(bool narrow = false, const std::string& language = {});
    // Where the user is.
    std::int64_t Today();
    text::CivilDate DateOf(std::int64_t millis);
    std::int64_t MillisOf(int year, int month, int day);
    int DayOfWeek(std::int64_t millis);
    int DaysInMonth(int year, int month);
    bool IsLeapYear(int year);

}

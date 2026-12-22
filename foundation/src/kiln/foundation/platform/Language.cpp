#include "kiln/foundation/platform/Language.h"

#include "kiln/text/CaseMapping.h"
#include "kiln/text/LocaleFormat.h"

#include <algorithm>

namespace kiln::foundation::platform {

    namespace {
        std::string Or(const std::string& tag) { return tag.empty() ? text::Locale::Current().ToLanguageTag() : tag; }
    }

    Language LanguageOf(const std::string& tag) { return Language(tag.empty() ? text::Locale::Current() : text::Locale(tag)); }
    int BestLanguage(const std::vector<std::string>& tags) {
        // In the user's order, not in the app's.
        for (const auto& wanted : text::LocaleList::Current())
            for (std::size_t i = 0; i < tags.size(); ++i)
                if (text::LocaleList::MatchesLanguageAndScript(text::Locale(tags[i]), wanted)) return int(i);
        return -1;
    }
    bool IsSameLanguage(const std::string& tag, const std::string& other) {
        return text::LocaleList::MatchesLanguageAndScript(text::Locale(tag), text::Locale(other));
    }

    std::string UpperCase(const std::string& t, const std::string& l) { return text::ToUpperCase(std::string_view(t), Or(l)); }
    std::string LowerCase(const std::string& t, const std::string& l) { return text::ToLowerCase(std::string_view(t), Or(l)); }
    std::string Capitalize(const std::string& t, const std::string& l) { return text::Capitalize(std::string_view(t), Or(l)); }
    std::string Decapitalize(const std::string& t, const std::string& l) { return text::Decapitalize(std::string_view(t), Or(l)); }

    std::string FormatNumber(std::int64_t number, const std::string& l) {
        const text::FormatArg arg[] = { number };
        return text::FormatJava("%,d", arg, Or(l));
    }
    std::string FormatReal(double number, int decimals, const std::string& l) {
        const text::FormatArg arg[] = { number };
        return text::FormatJava("%,." + std::to_string(std::max(decimals, 0)) + "f", arg, Or(l));
    }
    std::string DecimalSeparator(const std::string& l) { return std::string(text::LocaleDecimalSeparator(Or(l))); }
    std::string GroupingSeparator(const std::string& l) { return std::string(text::LocaleGroupingSeparator(Or(l))); }

    std::string FormatDate(std::int64_t millis, const std::string& skeleton, const std::string& l) { return text::DateFormat().FormatSkeleton(millis, skeleton, Or(l)); }
    std::string FormatDateAs(std::int64_t millis, const std::string& pattern, const std::string& l) { return text::DateFormat().FormatPattern(millis, pattern, Or(l)); }
    std::optional<std::int64_t> ParseDate(const std::string& t, const std::string& pattern, const std::string& l) {
        const auto d = text::DateFormat().Parse(t, pattern, Or(l));
        return d ? std::optional(text::UtcMillis(*d)) : std::nullopt;
    }
    std::string ShortDatePattern(const std::string& l) { return text::DateFormat().ShortDatePattern(Or(l)); }
    int FirstDayOfWeek(const std::string& l) { return text::DateFormat().FirstDayOfWeek(Or(l)); }
    std::vector<std::string> WeekdayNames(bool narrow, const std::string& l) {
        std::vector<std::string> all;
        for (const auto& [full, one] : text::DateFormat().WeekdayNames(Or(l))) all.push_back(narrow ? one : full);
        return all;
    }
    std::int64_t Today() { return text::UtcMillis(text::DateFormat().Today()); }
    text::CivilDate DateOf(std::int64_t millis) { return text::CivilFromUtcMillis(millis); }
    std::int64_t MillisOf(int year, int month, int day) { return text::DaysFromCivil(year, month, day) * text::MillisPerDay; }
    int DayOfWeek(std::int64_t millis) { return text::IsoDayOfWeek(text::CivilFromUtcMillis(millis)); }
    int DaysInMonth(int year, int month) { return text::DaysInMonth(year, month); }
    bool IsLeapYear(int year) { return text::IsLeapYear(year); }

}

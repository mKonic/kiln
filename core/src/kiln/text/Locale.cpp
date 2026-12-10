// java.util.Locale.forLanguageTag's splitting (language, script, region), for Compose's Locale.
#include "kiln/text/Locale.h"

#include "kiln/ui/PlatformServices.h"

#include <algorithm>
#include <cctype>
#include <climits>

#if defined(__ANDROID__)
#include <unicode/uloc.h>
#endif

namespace kiln::text {

    namespace {
        bool Alpha(std::string_view s) { return std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isalpha(c); }); }
        bool Digits(std::string_view s) { return std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c); }); }
        std::string Lower(std::string_view s) {
            std::string r(s);
            for (char& c : r) c = char(std::tolower(static_cast<unsigned char>(c)));
            return r;
        }
        // LocaleList.getLikelyScript: the script, else ICU's likely one (uloc_addLikelySubtags).
        std::string LikelyScript(const Locale& l) {
            if (!l.Script().empty()) return l.Script();
#if defined(__ANDROID__)
            UErrorCode err = U_ZERO_ERROR;
            char max[ULOC_FULLNAME_CAPACITY], script[ULOC_SCRIPT_CAPACITY];
            uloc_addLikelySubtags(l.ToLanguageTag().c_str(), max, sizeof max, &err);
            if (U_FAILURE(err)) return {};
            const int32_t n = uloc_getScript(max, script, sizeof script, &err);
            if (U_FAILURE(err) || n <= 0) return {};
            return std::string(script, std::size_t(n));
#else
            return {};
#endif
        }
        bool IsPseudoLocale(const Locale& l) {
            return l.Script().empty() && ((l.Language() == "en" && l.Region() == "XA") || (l.Language() == "ar" && l.Region() == "XB"));
        }
        std::string Upper(std::string_view s) {
            std::string r(s);
            for (char& c : r) c = char(std::toupper(static_cast<unsigned char>(c)));
            return r;
        }
    }

    Locale::Locale(std::string_view tag) {
        std::vector<std::string_view> parts;
        std::size_t start = 0;
        while (start <= tag.size()) {
            const std::size_t end = std::min(tag.find_first_of("-_", start), tag.size());
            parts.push_back(tag.substr(start, end - start));
            start = end + 1;
        }
        std::size_t i = 0;
        if (i < parts.size() && parts[i].size() >= 2 && parts[i].size() <= 8 && Alpha(parts[i])) m_Language = Lower(parts[i++]);
        else if (i < parts.size() && parts[i].empty()) ++i;
        if (i < parts.size() && parts[i].size() == 4 && Alpha(parts[i])) {
            m_Script = Lower(parts[i++]);
            m_Script[0] = char(std::toupper(static_cast<unsigned char>(m_Script[0])));
        }
        if (i < parts.size() && ((parts[i].size() == 2 && Alpha(parts[i])) || (parts[i].size() == 3 && Digits(parts[i])))) m_Region = Upper(parts[i++]);
        for (; i < parts.size(); ++i) {
            if (parts[i].empty()) continue;
            if (!m_Rest.empty()) m_Rest += '-';
            m_Rest += parts[i];
        }
        if (m_Language == "und") m_Language.clear();
    }

    Locale Locale::Current() { return Locale(ui::CurrentLocale()); }

    std::string Locale::ToLanguageTag() const {
        std::string out = m_Language.empty() ? "und" : m_Language;
        if (!m_Script.empty()) out += "-" + m_Script;
        if (!m_Region.empty()) out += "-" + m_Region;
        if (!m_Rest.empty()) out += "-" + m_Rest;
        return out;
    }

    LocaleList::LocaleList(std::string_view tags) {
        std::size_t start = 0;
        while (start <= tags.size()) {
            const std::size_t end = std::min(tags.find(',', start), tags.size());
            std::string_view t = tags.substr(start, end - start);
            while (!t.empty() && t.front() == ' ') t.remove_prefix(1);
            while (!t.empty() && t.back() == ' ') t.remove_suffix(1);
            if (!t.empty()) m_Locales.emplace_back(t);
            start = end + 1;
        }
    }

    LocaleList LocaleList::Current() {
        std::vector<Locale> out;
        for (const std::string& t : ui::CurrentLocaleList()) out.emplace_back(t);
        return LocaleList(std::move(out));
    }

    bool LocaleList::Contains(const Locale& l) const { return std::find(m_Locales.begin(), m_Locales.end(), l) != m_Locales.end(); }
    bool LocaleList::ContainsAll(const std::vector<Locale>& ls) const {
        return std::all_of(ls.begin(), ls.end(), [&](const Locale& l) { return Contains(l); });
    }

    std::string LocaleList::ToLanguageTags() const {
        std::string out;
        for (const Locale& l : m_Locales) {
            if (!out.empty()) out += ",";
            out += l.ToLanguageTag();
        }
        return out;
    }


    int LocaleList::IndexOf(const Locale& l) const {
        const auto it = std::find(m_Locales.begin(), m_Locales.end(), l);
        return it == m_Locales.end() ? -1 : int(it - m_Locales.begin());
    }

    bool LocaleList::MatchesLanguageAndScript(const Locale& supported, const Locale& desired) {
        if (supported == desired) return true;
        if (supported.Language() != desired.Language()) return false;
        if (IsPseudoLocale(supported) || IsPseudoLocale(desired)) return false;
        const std::string supportedScript = LikelyScript(supported);
        if (supportedScript.empty()) return supported.Region().empty() || supported.Region() == desired.Region();
        return supportedScript == LikelyScript(desired);
    }

    int LocaleList::GetFirstMatchIndex(const std::vector<std::string>& supportedLocales) const {
        // LocaleList.computeFirstMatchIndex (English not assumed supported).
        if (m_Locales.size() == 1) return 0;
        if (m_Locales.empty()) return -1;
        int best = INT_MAX;
        for (const std::string& tag : supportedLocales) {
            const Locale supported(tag);
            for (int i = 0; i < int(m_Locales.size()) && i < best; ++i)
                if (MatchesLanguageAndScript(supported, m_Locales[std::size_t(i)])) {
                    if (i == 0) return 0;
                    best = i;
                }
        }
        return best == INT_MAX ? 0 : best;
    }

    std::optional<Locale> LocaleList::GetFirstMatch(const std::vector<std::string>& supportedLocales) const {
        const int i = GetFirstMatchIndex(supportedLocales);
        return i < 0 ? std::nullopt : std::optional<Locale>(m_Locales[std::size_t(i)]);
    }

    LocaleList LocaleList::GetAdjustedDefault() {
        // LocaleList.setDefault(list, index): the default locale moved to the front.
        LocaleList list = Current();
        const Locale current = Locale::Current();
        const int i = list.IndexOf(current);
        if (i > 0) std::rotate(list.m_Locales.begin(), list.m_Locales.begin() + i, list.m_Locales.begin() + i + 1);
        else if (i < 0 && !current.Language().empty()) list.m_Locales.insert(list.m_Locales.begin(), current);
        return list;
    }
}

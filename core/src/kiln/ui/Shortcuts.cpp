#include "kiln/ui/Shortcuts.h"
#include "kiln/PlatformPart.h"

#include "kiln/Log.h"

#include <algorithm>

namespace kiln::ui {

    namespace {
        ShortcutHost& Host() {
            KILN_PLATFORM_PART(shortcuts);
            static auto* h = new ShortcutHost;
            return *h;
        }
        // ShortcutInfoCompat.Builder.build: a conversation is long-lived, its id its locus id.
        Shortcut Built(Shortcut s) {
            if (s.isConversation) {
                if (s.locusId.empty()) s.locusId = s.id;
                s.longLived = true;
            }
            return s;
        }
        // build()'s check (it throws there): a shortcut needs a label.
        bool Valid(const std::vector<Shortcut>& list) {
            for (const Shortcut& s : list)
                if (s.shortLabel.empty()) {
                    log::Error("kiln", "shortcut {}: not published: it has no shortLabel", s.id);
                    return false;
                }
            return true;
        }
        // removeShortcutsExcludedFromSurface: before Android 13 (which has setExcludedFromSurfaces)
        // shortcuts kept off the launcher are not published.
        std::vector<Shortcut> Publishable(const std::vector<Shortcut>& list) {
            const int sdk = Host().sdk ? Host().sdk() : 0;
            std::vector<Shortcut> out;
            out.reserve(list.size());
            for (const Shortcut& s : list)
                if (sdk > 32 || (s.excludedFromSurfaces & kShortcutSurfaceLauncher) == 0) out.push_back(Built(s));
            return out;
        }
        bool Publish(const kiln::Function<bool(const std::vector<Shortcut>&)>& f, const std::vector<Shortcut>& list) {
            return f && Valid(list) && f(Publishable(list));
        }
        std::vector<std::string> Ids(const std::vector<Shortcut>& list) {
            std::vector<std::string> ids;
            for (const Shortcut& s : list) ids.push_back(s.id);
            return ids;
        }
    }

    bool SetDynamicShortcuts(const std::vector<Shortcut>& s) { return Publish(Host().set, s); }
    bool AddDynamicShortcuts(const std::vector<Shortcut>& s) { return Publish(Host().add, s); }
    bool UpdateShortcuts(const std::vector<Shortcut>& s) { return Publish(Host().update, s); }
    bool PushDynamicShortcut(const Shortcut& s) {
        // pushDynamicShortcut: a launcher that takes none gets nothing.
        if (!Host().push || !Valid({ s }) || GetMaxShortcutCountPerActivity() == 0) return false;
        const std::vector<Shortcut> list = Publishable({ s });
        return !list.empty() && Host().push(list);
    }
    void EnableShortcuts(const std::vector<Shortcut>& s) {
        if (Host().enable) Host().enable(Ids(Publishable(s)));
    }
    void DisableShortcuts(const std::vector<std::string>& ids, const std::string& message) {
        if (Host().disable) Host().disable(ids, message);
    }
    void RemoveDynamicShortcuts(const std::vector<std::string>& ids) { if (Host().remove) Host().remove(ids); }
    void RemoveAllDynamicShortcuts() { if (Host().removeAll) Host().removeAll(); }
    void ReportShortcutUsed(const std::string& id) { if (Host().reportUsed) Host().reportUsed(id); }
    bool RequestPinShortcut(const Shortcut& s) {
        return Host().requestPin && Valid({ s }) && IsRequestPinShortcutSupported() && Host().requestPin(Built(s));
    }
    bool FinishWithShortcutResult(const Shortcut& s) { return Host().finishWithResult && Valid({ s }) && Host().finishWithResult(Built(s)); }
    std::vector<Shortcut> GetShortcuts(int matchFlags) { return Host().get ? Host().get(matchFlags) : std::vector<Shortcut>{}; }
    std::vector<Shortcut> GetDynamicShortcuts() { return GetShortcuts(kShortcutMatchDynamic); }
    std::vector<std::string> DynamicShortcutIds() { return Ids(GetDynamicShortcuts()); }
    void RemoveLongLivedShortcuts(const std::vector<std::string>& ids) { if (Host().removeLongLived) Host().removeLongLived(ids); }
    int GetMaxShortcutCountPerActivity() { return Host().number ? Host().number(0) : 0; }
    int GetIconMaxWidth() { return Host().number ? Host().number(1) : 0; }
    int GetIconMaxHeight() { return Host().number ? Host().number(2) : 0; }
    bool IsRateLimitingActive() { return Host().query && Host().query(0); }
    bool IsRequestPinShortcutSupported() { return Host().query && Host().query(1); }
    void SetShortcutHost(ShortcutHost host) { Host() = std::move(host); }

}

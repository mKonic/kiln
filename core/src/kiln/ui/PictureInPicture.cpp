#include "kiln/ui/PictureInPicture.h"
#include "kiln/PlatformPart.h"

#include "kiln/runtime/State.h"

#include <stdexcept>

namespace kiln::ui {

    namespace {
        PictureInPictureHost& Host() {
            KILN_PLATFORM_PART(picture_in_picture);
            static auto* h = new PictureInPictureHost;
            return *h;
        }
        rt::State<bool>& InPip() { static auto* s = new rt::State<bool>(false); return *s; }
        ScreenOrientation& Requested() { static ScreenOrientation o = ScreenOrientation::Unspecified; return o; }
    }

    namespace {
        // The applied params' actions by id, for their clicks.
        std::vector<PictureInPictureAction>& Applied() { static auto* a = new std::vector<PictureInPictureAction>; return *a; }

        void RequirePrimary(const std::vector<PictureInPictureAction>& actions, const std::optional<std::string>& primary, const char* message) {
            if (!primary) return;
            for (const auto& a : actions)
                if (a.id == *primary) return;
            throw std::invalid_argument(message);
        }

        bool Apply(const PictureInPictureParams& params, bool enter) {
            RequirePrimary(params.actions, params.primaryAction, "Primary action must be one of the actions.");
            RequirePrimary(params.overlayActions, params.primaryOverlayAction, "Primary overlay action must be one of the overlay actions.");
            if (!Host().apply || !Host().apply(params, enter)) return false;
            auto& applied = Applied();
            applied.clear();
            applied.insert(applied.end(), params.actions.begin(), params.actions.end());
            applied.insert(applied.end(), params.overlayActions.begin(), params.overlayActions.end());
            if (params.closeAction) applied.push_back(*params.closeAction);
            return true;
        }
    }

    bool EnterPictureInPictureMode(const PictureInPictureParams& params) { return Apply(params, true); }
    bool SetPictureInPictureParams(const PictureInPictureParams& params) { return Apply(params, false); }

    void PictureInPictureActionClicked(const std::string& id) {
        // A copy: the click may apply other params.
        kiln::Function<void()> onClick;
        for (const auto& a : Applied())
            if (a.id == id && a.enabled) { onClick = a.onClick; break; }
        if (onClick) onClick();
    }
    bool IsInPictureInPictureMode() { return InPip().Get(); }

    void SetRequestedOrientation(ScreenOrientation orientation) {
        Requested() = orientation;
        if (Host().setOrientation) Host().setOrientation(int(orientation));
    }
    ScreenOrientation RequestedOrientation() {
        return Host().orientation ? ScreenOrientation(Host().orientation()) : Requested();
    }

    void SetPictureInPictureHost(PictureInPictureHost host) { Host() = std::move(host); }
    namespace {
        rt::State<PictureInPictureUiState>& UiState() {
            static auto* s = new rt::State<PictureInPictureUiState>(PictureInPictureUiState{});
            return *s;
        }
    }
    PictureInPictureUiState GetPictureInPictureUiState() { return UiState().Get(); }
    void SetPictureInPictureUiState(PictureInPictureUiState state) {
        if (!(UiState().Peek() == state)) UiState().Set(state);
    }

    void SetInPictureInPictureMode(bool inPip) {
        if (InPip().Peek() != inPip) InPip().Set(inPip);
    }

}

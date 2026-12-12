#pragma once

// Picture-in-picture and the requested screen orientation of the activity (Activity's
// enterPictureInPictureMode, setPictureInPictureParams, isInPictureInPictureMode,
// setRequestedOrientation). The app's activity declares android:supportsPictureInPicture="true"
// (ACTIVITY_ATTRIBUTES in kiln_add_app); without it, or off Android, entering fails.
//
//   if (ui::IsInPictureInPictureMode()) VideoOnly(); else VideoWithControls();
//   ui::SetPictureInPictureParams({ .aspectWidth = 16, .aspectHeight = 9, .autoEnter = true });

#include "kiln/ui/Geometry.h"
#include <kiln/Function.h>

#include <optional>
#include <string>
#include <vector>

namespace kiln::ui {

    // RemoteAction: a button in the picture-in-picture window. `id` names it among the params'
    // actions; onClick runs on the UI thread when it is tapped. `icon` is a drawable resource
    // name (the app's, else Android's, e.g. "ic_media_pause") or "asset:" and a path in the
    // app's assets; empty is the app's icon. Compared without onClick.
    struct PictureInPictureAction {
        std::string id;
        std::string title, contentDescription;
        std::string icon;
        bool enabled = true;
        bool showIcon = true;   // setShouldShowIcon: false shows the title instead
        kiln::Function<void()> onClick;
        bool operator==(const PictureInPictureAction& o) const {
            return id == o.id && title == o.title && contentDescription == o.contentDescription && icon == o.icon && enabled == o.enabled &&
                   showIcon == o.showIcon;
        }
    };

    struct PictureInPictureParams {
        // The window's aspect ratio (Rational); 0: the platform's. Android allows 2.39:1 to
        // 1:2.39 and refuses others.
        int aspectWidth = 0, aspectHeight = 0;
        // The part of the window shown in picture-in-picture, in window pixels: the system
        // animates from it (setSourceRectHint).
        std::optional<IntRect> sourceRectHint;
        // Enter by itself when the user leaves the app (setAutoEnterEnabled).
        bool autoEnter = false;
        // Resize without a cross-fade (setSeamlessResizeEnabled): for video, not for text.
        bool seamlessResize = true;
        std::string title, subtitle;   // Android 13+
        // The menu's actions (setActions), and the one it highlights: an id among them, else
        // std::invalid_argument ("Primary action must be one of the actions."). The primary
        // action is used on Android 17 QPR2 (37.2) and later.
        std::vector<PictureInPictureAction> actions;
        std::optional<std::string> primaryAction;
        // Shown on the window without opening the menu (setOverlayActions), such as a media
        // app's call to action and skip, and the one highlighted among them. Android 37.2+.
        std::vector<PictureInPictureAction> overlayActions;
        std::optional<std::string> primaryOverlayAction;
        // Replaces the window's close button (setCloseAction). Android 13+.
        std::optional<PictureInPictureAction> closeAction;
        // The aspect ratio of the expanded window on devices that expand it (setExpandedAspectRatio);
        // 0: none. Android 13+.
        int expandedAspectWidth = 0, expandedAspectHeight = 0;
        bool operator==(const PictureInPictureParams&) const = default;
    };

    // Enters picture-in-picture with the params; false when the activity or device cannot. Both
    // throw std::invalid_argument for a primary action that isn't one of its list's.
    bool EnterPictureInPictureMode(const PictureInPictureParams& params = {});
    // The params for later: the next enter, auto-enter and the window's aspect ratio while in it.
    bool SetPictureInPictureParams(const PictureInPictureParams& params);
    // Whether the activity is in picture-in-picture now. Content that reads it recomposes when
    // it enters or leaves.
    bool IsInPictureInPictureMode();

    // PictureInPictureUiState (onPictureInPictureUiStateChanged): stashed is the window tucked
    // at the screen's edge (show less, keep playing); transitioningToPip is the animation into
    // picture-in-picture having started (Android 15+), the time to hide controls. Observable.
    struct PictureInPictureUiState {
        bool stashed = false;
        bool transitioningToPip = false;
        bool operator==(const PictureInPictureUiState&) const = default;
    };
    PictureInPictureUiState GetPictureInPictureUiState();

    // ActivityInfo.SCREEN_ORIENTATION_*.
    enum class ScreenOrientation : int {
        Unspecified = -1, Landscape = 0, Portrait = 1, User = 2, Behind = 3, Sensor = 4, NoSensor = 5,
        SensorLandscape = 6, SensorPortrait = 7, ReverseLandscape = 8, ReversePortrait = 9, FullSensor = 10,
        UserLandscape = 11, UserPortrait = 12, FullUser = 13, Locked = 14,
    };
    // Activity.setRequestedOrientation / getRequestedOrientation.
    void SetRequestedOrientation(ScreenOrientation orientation);
    ScreenOrientation RequestedOrientation();

    // The host.
    struct PictureInPictureHost {
        kiln::Function<bool(const PictureInPictureParams&, bool enter)> apply;
        kiln::Function<void(int)> setOrientation;
        kiln::Function<int()> orientation;
    };
    void SetPictureInPictureHost(PictureInPictureHost host);
    // An action of the last params applied was tapped: runs its onClick.
    void PictureInPictureActionClicked(const std::string& id);
    void SetInPictureInPictureMode(bool inPip);
    void SetPictureInPictureUiState(PictureInPictureUiState state);

}

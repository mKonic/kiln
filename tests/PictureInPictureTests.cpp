// ui::PictureInPicture: the calls go to the host, and the mode is observable state.
#include "Check.h"

#include "kiln/runtime/Composition.h"
#include "kiln/ui/LayoutNode.h"
#include "kiln/ui/PictureInPicture.h"

using namespace kiln;

TEST(PictureInPictureGoesThroughTheHostAndIsState) {
    std::vector<std::pair<ui::PictureInPictureParams, bool>> calls;
    int orientation = -1;
    // No host: nothing can enter.
    ui::SetPictureInPictureHost({});
    CHECK(!ui::EnterPictureInPictureMode());
    ui::SetPictureInPictureHost({
        .apply = [&](const ui::PictureInPictureParams& p, bool enter) { calls.emplace_back(p, enter); return p.aspectWidth <= 239; },
        .setOrientation = [&](int o) { orientation = o; },
        .orientation = [&] { return orientation; },
    });
    CHECK(ui::SetPictureInPictureParams({ .aspectWidth = 16, .aspectHeight = 9, .sourceRectHint = ui::IntRect{ 0, 0, 160, 90 }, .autoEnter = true }));
    CHECK(ui::EnterPictureInPictureMode({ .aspectWidth = 4, .aspectHeight = 3, .title = "Video" }));
    CHECK(!ui::EnterPictureInPictureMode({ .aspectWidth = 1000, .aspectHeight = 1 }));
    CHECK(calls.size() == 3 && !calls[0].second && calls[0].first.autoEnter && calls[0].first.sourceRectHint && calls[1].second && calls[1].first.title == "Video");
    ui::SetRequestedOrientation(ui::ScreenOrientation::SensorLandscape);
    CHECK(orientation == 6 && ui::RequestedOrientation() == ui::ScreenOrientation::SensorLandscape);

    ui::Owner owner;
    rt::Composition composition{ owner.Root(), rt::Dispatcher::Main() };
    std::vector<bool> seen;
    composition.SetContent([&] { seen.push_back(ui::IsInPictureInPictureMode()); });
    composition.Recompose();
    ui::SetInPictureInPictureMode(true);
    rt::Observation::ApplyChanges();
    rt::Composition::RecomposeAll();
    ui::SetInPictureInPictureMode(true);   // unchanged: no recomposition
    rt::Observation::ApplyChanges();
    rt::Composition::RecomposeAll();
    ui::SetInPictureInPictureMode(false);
    rt::Observation::ApplyChanges();
    rt::Composition::RecomposeAll();
    CHECK(seen == (std::vector<bool>{ false, true, false }));
    ui::SetPictureInPictureHost({});
}

// PictureInPictureParamsCompatTest: the primary actions must be in their lists, the host gets
// every action, and a tap runs the applied action's onClick (only while it's enabled).
TEST(PictureInPictureActionsCheckPrimariesAndDeliverClicks) {
    std::vector<ui::PictureInPictureParams> applied;
    ui::SetPictureInPictureHost({ .apply = [&](const ui::PictureInPictureParams& p, bool) { applied.push_back(p); return true; } });
    std::vector<std::string> clicked;
    const auto action = [&](std::string id, bool enabled = true) {
        return ui::PictureInPictureAction{ .id = id, .title = id, .icon = "ic_media_play", .enabled = enabled, .onClick = [&clicked, id] { clicked.push_back(id); } };
    };
    bool threw = false;
    try {
        ui::SetPictureInPictureParams({ .actions = { action("play") }, .primaryAction = "skip" });
    } catch (const std::invalid_argument& e) {
        threw = std::string(e.what()) == "Primary action must be one of the actions.";
    }
    CHECK(threw);
    threw = false;
    try {
        ui::SetPictureInPictureParams({ .overlayActions = { action("cta") }, .primaryOverlayAction = "play" });
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);
    CHECK(applied.empty());   // refused before reaching the host

    CHECK(ui::SetPictureInPictureParams({ .actions = { action("play"), action("next", false) }, .primaryAction = "play",
                                          .overlayActions = { action("cta"), action("skip") }, .primaryOverlayAction = "cta",
                                          .closeAction = action("close"), .expandedAspectWidth = 1, .expandedAspectHeight = 1 }));
    CHECK_EQ(applied.size(), std::size_t(1));
    CHECK(applied[0].actions.size() == 2 && applied[0].overlayActions.size() == 2 && applied[0].closeAction && applied[0].primaryOverlayAction == "cta");
    for (const char* id : { "play", "next", "skip", "close", "unknown" }) ui::PictureInPictureActionClicked(id);
    CHECK(clicked == std::vector<std::string>({ "play", "skip", "close" }));
    // New params replace the actions: the old ones no longer run.
    CHECK(ui::SetPictureInPictureParams({ .actions = { action("pause") } }));
    clicked.clear();
    ui::PictureInPictureActionClicked("play");
    ui::PictureInPictureActionClicked("pause");
    CHECK(clicked == std::vector<std::string>({ "pause" }));
    ui::SetPictureInPictureParams({});
    ui::SetPictureInPictureHost({});
}

#pragma once

#include "kiln/ui/Configuration.h"
#include "kiln/ui/Geometry.h"
#include "kiln/ui/Insets.h"
#include "kiln/text/Locale.h"
#include <kiln/Function.h>

#include <array>

namespace kiln::test {
    // A composition-local test environment, without changing the hosting device or affecting
    // sibling content. Then() applies the second override inside the first.
    // What a configuration says of a screen of this size: its sides, orientation and layout.
    void SetScreenSize(ui::Configuration& c, ui::DpSize size);

    class DeviceConfigurationOverride {
    public:
        using Content = kiln::Function<void()>;
        using Wrapper = kiln::Function<void(Content)>;

        explicit DeviceConfigurationOverride(Wrapper wrap) : m_Wrap(std::move(wrap)) {}
        void Override(Content content) const { m_Wrap(std::move(content)); }
        DeviceConfigurationOverride Then(DeviceConfigurationOverride other) const;

        static DeviceConfigurationOverride DarkMode(bool enabled);
        static DeviceConfigurationOverride RoundScreen(bool enabled);
        static DeviceConfigurationOverride FontScale(float scale);
        static DeviceConfigurationOverride FontWeightAdjustment(int adjustment);
        static DeviceConfigurationOverride Locales(text::LocaleList locales);
        static DeviceConfigurationOverride Keyboard(int type, bool hardKeyboardHidden = false, bool hidden = false);
        static DeviceConfigurationOverride Navigation(int type, bool hidden = false);
        static DeviceConfigurationOverride Touchscreen(bool enabled);
        static DeviceConfigurationOverride UiMode(int type);

        struct Insets {
            ui::InsetsValue value, ignoringVisibility;
            bool visible = false;
        };
        using InsetTypes = std::array<Insets, static_cast<std::size_t>(ui::InsetsType::Count)>;
        static DeviceConfigurationOverride WindowInsets(InsetTypes types, std::vector<ui::InsetsRect> cutouts = {});
        static DeviceConfigurationOverride LayoutDirection(ui::LayoutDirection direction);
        static DeviceConfigurationOverride ForcedSize(ui::DpSize size);
        static DeviceConfigurationOverride WindowSize(ui::DpSize size);

    private:
        Wrapper m_Wrap;
    };
}

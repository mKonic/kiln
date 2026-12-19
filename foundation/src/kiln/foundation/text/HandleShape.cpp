#include "kiln/foundation/text/HandleShape.h"

#include <array>

namespace kiln::foundation {

    const std::shared_ptr<const gfx::Shape>& HandleOutline(HandleShape shape) {
        static const auto make = [](HandleShape s) -> std::shared_ptr<const gfx::Shape> {
            return std::make_shared<gfx::GenericShape>([s](gfx::Path& p, ui::Size size, ui::LayoutDirection) {
                // Like createHandleImage: a circle with its upper-left corner filled in. The radius
                // comes from the width, also for the cursor icon, which is not square.
                const float r = size.width / 2;
                p.MoveTo(0, 0);
                p.LineTo(r, 0);
                p.ArcTo({ 0, 0, 2 * r, 2 * r }, -90, 270, false);
                p.Close();
                constexpr float k = 0.70710678f;   // sin and cos of 45 degrees
                if (s == HandleShape::SelectionLeft) p.Transform({ -1, 0, 0, 1, size.width, 0 });
                else if (s == HandleShape::Cursor) p.Transform({ k, k, -k, k, r, 0 });
            });
        };
        static const std::array shapes{ make(HandleShape::SelectionLeft), make(HandleShape::SelectionRight), make(HandleShape::Cursor) };
        return shapes[std::size_t(shape)];
    }

}

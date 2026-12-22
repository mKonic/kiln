#include "kiln/foundation/platform/Launchers.h"

#include <algorithm>

namespace kiln::foundation::platform {

    ui::Bundle ToBundle(const std::vector<Extra>& extras) {
        ui::Bundle b;
        for (const auto& e : extras) {
            if (e.text) b.Put(e.name, *e.text);
            else if (!e.texts.empty()) b.Put(e.name, e.texts);
            else if (e.flag) b.Put(e.name, *e.flag);
            else if (e.number) b.Put(e.name, std::int32_t(*e.number));
            else if (e.longNumber) b.Put(e.name, *e.longNumber);
            else if (e.uri) b.Put(e.name, ui::BundleUri{ *e.uri });
            else if (!e.uris.empty()) b.Put(e.name, ui::BundleUriList{ e.uris });
            else if (!e.numbers.empty()) b.Put(e.name, std::vector<std::int32_t>(e.numbers.begin(), e.numbers.end()));
            else b.Put(e.name, std::optional(e.bytes));
        }
        return b;
    }
    std::vector<std::string> ExtraValues::Names() const {
        std::vector<std::string> all;
        for (const auto& [name, value] : m_B.entries) all.push_back(name);
        return all;
    }
    std::optional<std::string> ExtraValues::Text(const std::string& name) const {
        const auto* v = m_B.Get(name);
        if (!v) return std::nullopt;
        if (const auto* uri = std::get_if<ui::BundleUri>(v)) return uri->uri;
        const auto* s = std::get_if<std::string>(v);
        return s ? std::optional(*s) : std::nullopt;
    }
    std::int64_t ExtraValues::Number(const std::string& name, std::int64_t otherwise) const {
        const auto* v = m_B.Get(name);
        if (!v) return otherwise;
        if (const auto* n = std::get_if<std::int64_t>(v)) return *n;
        if (const auto* n = std::get_if<std::int32_t>(v)) return *n;
        return otherwise;
    }
    std::vector<std::int64_t> ExtraValues::Numbers(const std::string& name) const {
        const auto* v = m_B.Get(name);
        const auto* all = v ? std::get_if<std::vector<std::int32_t>>(v) : nullptr;
        return all ? std::vector<std::int64_t>(all->begin(), all->end()) : std::vector<std::int64_t>{};
    }
    bool ExtraValues::Flag(const std::string& name, bool otherwise) const {
        const auto* v = m_B.Get(name);
        const auto* b = v ? std::get_if<bool>(v) : nullptr;
        return b ? *b : otherwise;
    }
    std::vector<std::string> ExtraValues::Texts(const std::string& name) const {
        const auto* v = m_B.Get(name);
        if (!v) return {};
        if (const auto* uris = std::get_if<ui::BundleUriList>(v)) return uris->uris;
        const auto* all = std::get_if<std::vector<std::string>>(v);
        return all ? *all : std::vector<std::string>{};
    }
    std::vector<std::uint8_t> ExtraValues::Bytes(const std::string& name) const {
        const auto* v = m_B.Get(name);
        const auto* b = v ? std::get_if<std::optional<std::vector<std::uint8_t>>>(v) : nullptr;
        return b && *b ? **b : std::vector<std::uint8_t>{};
    }
    std::optional<ExtraValues> ExtraValues::Inside(const std::string& name) const {
        const auto* b = m_B.GetBundle(name);
        return b ? std::optional(ExtraValues(*b)) : std::nullopt;
    }
    ui::Intent ToIntent(const ActivityRequest& r) {
        return { r.action, r.data, r.type, r.categories, r.packageName, r.className, r.flags, ToBundle(r.extras), r.clipUris };
    }

    ui::Intent IntentOf(const ActivityRequest& request) { return ToIntent(request); }
    bool StartActivity(const ActivityRequest& request, const ui::ActivityOptions& options) { return ui::StartActivity(ToIntent(request), options); }

    namespace {
        // Its input is the intent itself: what makes one is a function of the launcher.
        struct PickedUris final : ActivityResultContract<Intent, std::vector<std::string>> {
            Intent CreateIntent(const Intent& input) const override { return input; }
            std::vector<std::string> ParseResult(int code, const std::optional<Intent>& intent) const override { return contracts::ClipUrisIfOk(code, intent); }
        };
        struct Saved final : ActivityResultContract<Intent, bool> {
            Intent CreateIntent(const Intent& input) const override { return input; }
            bool ParseResult(int code, const std::optional<Intent>&) const override { return code == ui::kResultOk; }
        };
        template<typename T>
        T& Kept(rt::Key key) { return rt::Composition::Current()->RememberNew<T>({}, key); }
        // The same one each time: it is a key of the registration.
        template<typename C>
        const std::shared_ptr<const C>& One() {
            static const auto one = std::make_shared<const C>();
            return one;
        }
        template<typename L, typename I>
        bool Start(const L& launcher, const I& input) {
            try {
                launcher.value().Launch(input);
                return true;
            } catch (const ui::ActivityResultRegistry::ActivityNotFound&) {
                return false;
            }
        }
    }

    bool ActivityLauncher::Launch(const ActivityRequest& request) { return Start(launcher, ToIntent(request)); }
    ActivityLauncher& RememberActivityLauncher(kiln::Function<void(int, const ui::Intent*)> onResult, rt::Key key) {
        auto& l = Kept<ActivityLauncher>(key);
        std::shared_ptr<const ActivityResultContract<Intent, ActivityResult>> contract = One<contracts::StartActivityForResult>();
        l.launcher = RememberLauncherForActivityResult<Intent, ActivityResult>(contract, [onResult = std::move(onResult)](const ActivityResult& r) {
            if (onResult) onResult(r.resultCode, r.data ? &*r.data : nullptr);
        }, key);
        return l;
    }

    bool Picker::Launch(const Intent& intent) { return Start(launcher, intent); }
    bool Picker::PickMedia(const contracts::PickVisualMediaRequest& request) {
        return Launch(contracts::PickVisualMediaIntent(request, request.maxItems > 1 ? std::optional(request.maxItems) : std::nullopt));
    }
    bool Picker::GetContent(const std::string& mimeType, bool several) {
        return Launch(several ? contracts::GetMultipleContents{}.CreateIntent(mimeType) : contracts::GetContent{}.CreateIntent(mimeType));
    }
    bool Picker::OpenDocument(const std::vector<std::string>& mimeTypes, bool several) {
        return Launch(several ? contracts::OpenMultipleDocuments{}.CreateIntent(mimeTypes) : contracts::OpenDocument{}.CreateIntent(mimeTypes));
    }
    bool Picker::OpenFolder(std::optional<std::string> startAt) { return Launch(contracts::OpenDocumentTree{}.CreateIntent(startAt)); }
    bool Picker::CreateDocument(const std::string& mimeType, const std::string& name) { return Launch(contracts::CreateDocument{ mimeType }.CreateIntent(name)); }
    bool Picker::PickContact() { return Launch(contracts::PickContact{}.CreateIntent({})); }
    Picker& RememberPicker(kiln::Function<void(const Picked&)> onPicked, rt::Key key) {
        auto& p = Kept<Picker>(key);
        std::shared_ptr<const ActivityResultContract<Intent, std::vector<std::string>>> contract = One<PickedUris>();
        p.launcher = RememberLauncherForActivityResult<Intent, std::vector<std::string>>(contract, [onPicked = std::move(onPicked)](const std::vector<std::string>& uris) {
            if (onPicked) onPicked(Picked(uris));
        }, key);
        return p;
    }

    bool CameraApp::TakePicture(const std::string& uri) { return Start(launcher, contracts::TakePicture{}.CreateIntent(uri)); }
    bool CameraApp::CaptureVideo(const std::string& uri) { return Start(launcher, contracts::CaptureVideo{}.CreateIntent(uri)); }
    CameraApp& RememberCameraApp(kiln::Function<void(bool)> onResult, rt::Key key) {
        auto& c = Kept<CameraApp>(key);
        std::shared_ptr<const ActivityResultContract<Intent, bool>> contract = One<Saved>();
        c.launcher = RememberLauncherForActivityResult<Intent, bool>(contract, [onResult = std::move(onResult)](const bool& saved) { if (onResult) onResult(saved); }, key);
        return c;
    }

    bool Grants::HasAll() const { return std::all_of(m_All.begin(), m_All.end(), [](const auto& p) { return p.second; }); }
    void PermissionLauncher::Ask(const std::vector<std::string>& permissions) { launcher.value().Launch(permissions); }
    PermissionLauncher& RememberPermissionLauncher(kiln::Function<void(const Grants&)> onResult, rt::Key key) {
        auto& l = Kept<PermissionLauncher>(key);
        using All = std::map<std::string, bool>;
        std::shared_ptr<const ActivityResultContract<std::vector<std::string>, All>> contract = One<contracts::RequestMultiplePermissions>();
        l.launcher = RememberLauncherForActivityResult<std::vector<std::string>, All>(contract, [onResult = std::move(onResult)](const All& all) {
            if (onResult) onResult(Grants(all));
        }, key);
        return l;
    }

    bool ShareContent(const ui::ShareContent& content, std::optional<std::string> title) { return ui::Share(content, std::move(title)); }
    std::optional<SharedWithApp> ReadShare(const ui::Intent& intent) {
        auto share = ui::ReadShare(intent);
        return share ? std::optional<SharedWithApp>(std::move(*share)) : std::nullopt;
    }
    std::optional<std::string> ApplicationLabel(const std::string& packageName) { return ui::GetApplicationLabel(packageName); }
    namespace {
        std::optional<gfx::ImageBitmap> Decoded(const std::optional<std::vector<std::uint8_t>>& png) {
            if (!png) return std::nullopt;
            auto image = gfx::ImageBitmap::Decode(*png);
            return image.Pixels() ? std::optional(std::move(image)) : std::nullopt;
        }
    }
    std::optional<gfx::ImageBitmap> ApplicationIcon(const std::string& packageName) { return Decoded(ui::GetApplicationIcon(packageName)); }
    std::optional<gfx::ImageBitmap> ActivityIcon(const std::string& component) { return Decoded(ui::GetActivityIcon(component)); }

}

#include "kiln/foundation/platform/Browser.h"

#include <utility>

namespace kiln::foundation::platform {

    namespace {
        ui::CustomTabsOptions WithColors(ui::CustomTabsOptions o, std::optional<ui::CustomTabColorSchemeParams> light, std::optional<ui::CustomTabColorSchemeParams> dark) {
            if (light) o.colorSchemeParams[ui::customtabs::kColorSchemeLight] = *light;
            if (dark) o.colorSchemeParams[ui::customtabs::kColorSchemeDark] = *dark;
            return o;
        }
    }

    bool OpenBrowserTab(const std::string& url, const ui::CustomTabsOptions& options, std::optional<ui::CustomTabColorSchemeParams> light,
                        std::optional<ui::CustomTabColorSchemeParams> dark) {
        return ui::LaunchCustomTab(url, WithColors(options, std::move(light), std::move(dark)));
    }
    std::optional<std::string> BrowserPackage(const std::vector<std::string>& packages, bool ignoreDefault) { return ui::GetCustomTabsPackageName(packages, ignoreDefault); }
    bool BrowserHasPrivateTabs(const std::string& packageName) { return ui::IsEphemeralBrowsingSupported(packageName); }
    bool BrowserHasNetworkChoice(const std::string& packageName) { return ui::IsSetNetworkSupported(packageName); }
    bool BrowserHasSignInTabs(const std::string& packageName) { return ui::IsAuthTabSupported(packageName); }

    BrowserSession::~BrowserSession() { Disconnect(); }
    void BrowserSession::Connect(const std::string& packageName) {
        const auto name = packageName.empty() ? ui::GetCustomTabsPackageName() : std::optional(packageName);
        if (!name) return;
        // The callbacks hold the events, not this: they may still come after it is gone.
        binding = ui::BindCustomTabsService(*name, {
            .onConnected = [this](std::shared_ptr<ui::CustomTabsClient> c) {
                client = std::move(c);
                ui::CustomTabsCallback cb;
                cb.onWarmupCompleted = [e = events](const ui::Bundle&) { if (e->onWarmedUp) e->onWarmedUp(); };
                cb.onActivityLayout = [e = events](int left, int top, int right, int bottom, int state, const ui::Bundle&) {
                    if (e->onPlaced) e->onPlaced({ left, top, right, bottom, state });
                };
                cb.extraCallback = [e = events](const std::string& name, const ui::Bundle& values) { if (e->onOther) e->onOther(name, ExtraValues(values)); };
                cb.onNavigationEvent = [e = events](int event, const ui::Bundle&) { if (e->onNavigation) e->onNavigation(event); };
                cb.onMinimized = [e = events](const ui::Bundle&) { if (e->onMinimized) e->onMinimized(); };
                cb.onUnminimized = [e = events](const ui::Bundle&) { if (e->onRestored) e->onRestored(); };
                cb.onActivityResized = [e = events](int height, int width, const ui::Bundle&) { if (e->onResized) e->onResized(height, width); };
                cb.onMessageChannelReady = [e = events](const ui::Bundle&) { if (e->onMessagesReady) e->onMessagesReady(); };
                cb.onPostMessage = [e = events](const std::string& message, const ui::Bundle&) { if (e->onMessage) e->onMessage(message); };
                cb.onRelationshipValidationResult = [e = events](int relation, const std::string& origin, bool valid, const ui::Bundle&) {
                    if (e->onRelationChecked) e->onRelationChecked(relation, origin, valid);
                };
                session = client->NewSession(std::move(cb));
                client->Warmup(0);      // after the session, which hears when it is done
                if (session && (events->onScroll || events->onScrolledTo || events->onSessionEnded) && session->IsEngagementSignalsApiAvailable())
                    session->SetEngagementSignalsCallback({
                        .onVerticalScrollEvent = [e = events](bool up, const ui::Bundle&) { if (e->onScroll) e->onScroll(up); },
                        .onGreatestScrollPercentageIncreased = [e = events](int percent, const ui::Bundle&) { if (e->onScrolledTo) e->onScrolledTo(percent); },
                        .onSessionEnded = [e = events](bool interacted, const ui::Bundle&) { if (e->onSessionEnded) e->onSessionEnded(interacted); },
                    });
                connected.Set(session != nullptr);
            },
            .onDisconnected = [this] {
                session.reset();
                client.reset();
                connected.Set(false);
            },
        });
    }
    void BrowserSession::Disconnect() {
        session.reset();
        client.reset();
        if (binding) ui::UnbindCustomTabsService(std::exchange(binding, 0));
    }
    bool BrowserSession::MayOpen(const std::string& url) { return session && session->MayLaunchUrl(url); }
    bool BrowserSession::MayOpenOneOf(const std::vector<std::string>& urls) {
        if (!session || urls.empty()) return false;
        std::vector<ui::Bundle> others;
        for (std::size_t i = 1; i < urls.size(); ++i) {
            others.emplace_back();
            others.back().Put(ui::customtabs::kKeyUrl, ui::BundleUri{ urls[i] });
        }
        return session->MayLaunchUrl(urls.front(), {}, others);
    }
    bool BrowserSession::SetToolbarItem(int id, const ui::CustomTabIcon& icon, const std::string& description) { return session && session->SetToolbarItem(id, icon, description); }
    bool BrowserSession::SetSwipeUpLink(std::optional<std::string> deepLink) { return session && session->SetSecondaryToolbarSwipeUpGesture(std::move(deepLink)); }
    bool BrowserSession::GiveFile(const std::string& uri, int purpose) { return session && session->ReceiveFile(uri, purpose); }
    std::optional<ExtraValues> BrowserSession::Command(const std::string& name, const std::vector<Extra>& values) {
        auto answer = client ? client->ExtraCommand(name, ToBundle(values)) : std::nullopt;
        return answer ? std::optional(ExtraValues(std::move(*answer))) : std::nullopt;
    }
    bool BrowserSession::Open(const std::string& url, const ui::CustomTabsOptions& options, std::optional<ui::CustomTabColorSchemeParams> light,
                              std::optional<ui::CustomTabColorSchemeParams> dark) {
        auto o = WithColors(options, std::move(light), std::move(dark));
        o.session = session;
        return ui::LaunchCustomTab(url, o);
    }
    void BrowserSession::Prefetch(const std::vector<std::string>& urls, const ui::PrefetchOptions& options) { if (session) session->Prefetch(urls, options); }
    bool BrowserSession::RequestMessages(const std::string& origin, std::optional<std::string> targetOrigin) {
        return session && session->RequestPostMessageChannel(origin, std::move(targetOrigin));
    }
    bool BrowserSession::PostMessage(const std::string& message) { return session && session->PostMessage(message) == ui::customtabs::kResultSuccess; }
    bool BrowserSession::CheckRelation(int relation, const std::string& origin) { return session && session->ValidateRelationship(relation, origin); }
    bool BrowserSession::SetActionButton(const ui::CustomTabIcon& icon, const std::string& description) { return session && session->SetActionButton(icon, description); }
    BrowserSession& RememberBrowserSession(BrowserEvents events, const std::string& packageName, rt::Key key) {
        auto* c = rt::Composition::Current();
        auto& b = c->RememberNew<BrowserSession>({}, key);
        *b.events = std::move(events);
        c->DisposableEffect(rt::Keys(std::hash<std::string>{}(packageName)), [&b, packageName]() -> kiln::Function<void()> {
            b.Connect(packageName);
            return [&b] { b.Disconnect(); };
        }, key);
        return b;
    }

    namespace {
        AuthTabOptions Colored(const SignInPage& page, AuthTabOptions o) {
            if (page.light) o.colorSchemeParams[ui::customtabs::kColorSchemeLight] = *page.light;
            if (page.dark) o.colorSchemeParams[ui::customtabs::kColorSchemeDark] = *page.dark;
            return o;
        }
        bool Start(SignInPage& page, AuthTabRequest request) {
            try {
                page.launcher.value().Launch(request);
                return true;
            } catch (const ui::ActivityResultRegistry::ActivityNotFound&) {
                return false;
            }
        }
    }
    bool SignInPage::OpenForScheme(const std::string& url, const std::string& scheme, const AuthTabOptions& options) {
        return Start(*this, AuthTabRequest::ForScheme(AuthTabIntent(Colored(*this, options)), url, scheme));
    }
    void SignInPage::SetColors(std::optional<AuthTabColorSchemeParams> forLight, std::optional<AuthTabColorSchemeParams> forDark) {
        light = std::move(forLight);
        dark = std::move(forDark);
    }
    bool SignInPage::OpenForAddress(const std::string& url, const std::string& host, const std::string& path, const AuthTabOptions& options) {
        return Start(*this, AuthTabRequest::ForHttps(AuthTabIntent(Colored(*this, options)), url, host, path));
    }
    SignInPage& RememberSignInPage(kiln::Function<void(int, const std::optional<std::string>&)> onResult, rt::Key key) {
        auto& p = rt::Composition::Current()->RememberNew<SignInPage>({}, key);
        static const std::shared_ptr<const ActivityResultContract<AuthTabRequest, AuthResult>> contract = std::make_shared<const contracts::AuthenticateUser>();
        p.launcher = RememberLauncherForActivityResult<AuthTabRequest, AuthResult>(contract, [onResult = std::move(onResult)](const AuthResult& r) {
            if (onResult) onResult(r.resultCode, r.resultUri);
        }, key);
        return p;
    }

    std::optional<std::string> CredentialAnswer::PasskeyJson() const {
        auto signedIn = Text(ui::credentials::kBundleKeyAuthenticationResponseJson);
        return signedIn ? signedIn : Text(ui::credentials::kBundleKeyRegistrationResponseJson);
    }
    std::optional<std::string> CredentialAnswer::Text(const std::string& name) const {
        const std::string* s = credential.data.GetString(name);
        return s ? std::optional(*s) : std::nullopt;
    }
    namespace {
        CredentialAnswer Failed(const ui::CredentialException& e) {
            CredentialAnswer a;
            a.errorType = e.Type();
            a.errorMessage = e.what();
            return a;
        }
        rt::Task<CredentialAnswer> Create(ui::CreateCredentialRequest request) {
            CredentialAnswer a;
            try {
                auto r = co_await ui::CreateCredential(std::move(request));
                a.credential = { r.type, std::move(r.data) };
            } catch (const ui::CredentialException& e) {
                a = Failed(e);
            }
            co_return a;
        }
    }
    rt::Task<CredentialAnswer> CredentialManager::Get(CredentialsWanted w) {
        ui::GetCredentialRequest r;
        if (w.password) r.credentialOptions.push_back(ui::GetPasswordOption(std::move(w.passwordUserIds)));
        if (w.passkeyJson)
            r.credentialOptions.push_back(ui::GetPublicKeyCredentialOption(*w.passkeyJson, w.passkeyClientDataHash.empty() ? std::nullopt : std::optional(w.passkeyClientDataHash)));
        for (const auto& o : w.others) r.credentialOptions.push_back({ o.type, ToBundle(o.requestData), ToBundle(o.candidateQueryData), o.isSystemProviderRequired });
        r.origin = std::move(w.origin);
        r.preferImmediatelyAvailableCredentials = w.preferImmediatelyAvailable;
        r.preferIdentityDocUi = w.preferIdentityDocuments;
        CredentialAnswer a;
        try {
            a.credential = co_await ui::GetCredential(std::move(r));
        } catch (const ui::CredentialException& e) {
            a = Failed(e);
        }
        co_return a;
    }
    rt::Task<CredentialAnswer> CredentialManager::SavePassword(std::string userId, std::string password, CredentialSaving how) {
        return Create(ui::CreatePasswordRequest(userId, password, how.origin, how.preferImmediatelyAvailable, how.automatic, how.preferredProvider));
    }
    rt::Task<CredentialAnswer> CredentialManager::CreatePasskey(std::string json, CredentialSaving how) {
        return Create(ui::CreatePublicKeyCredentialRequest(json, how.clientDataHash.empty() ? std::nullopt : std::optional(how.clientDataHash), how.preferImmediatelyAvailable,
                                                           how.origin, how.automatic, how.afterPassword, how.preferredProvider));
    }
    rt::Task<CredentialAnswer> CredentialManager::SaveOther(OtherCredential c, CredentialSaving how) {
        return Create(ui::MakeCreateCredentialRequest(c.type, ToBundle(c.data), ToBundle(c.candidateQueryData), c.isSystemProviderRequired, how.automatic,
                                                      { c.userId, c.userDisplayName, how.preferredProvider }, how.origin, how.preferImmediatelyAvailable));
    }
    rt::Task<> CredentialManager::Clear() {
        try {
            co_await ui::ClearCredentialState();
        } catch (const ui::CredentialException&) {
            // Nothing to clear.
        }
    }
    CredentialManager& RememberCredentialManager(rt::Key key) { return rt::Composition::Current()->RememberNew<CredentialManager>({}, key); }

}

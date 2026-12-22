#pragma once

// The user's browser inside the app, and signing in, as values and callbacks, for languages other than
// C++ (kiln_platform.h, kpp::platform, kiln::platform). C++ apps use ui/CustomTabs.h,
// ui/CustomTabsClient.h, foundation/activity/AuthTab.h and ui/CredentialManager.h.

#include "kiln/foundation/activity/AuthTab.h"
#include "kiln/foundation/platform/Launchers.h"
#include "kiln/ui/CredentialManager.h"
#include "kiln/ui/CustomTabs.h"
#include "kiln/ui/CustomTabsClient.h"

namespace kiln::foundation::platform {

    // --- Browser tabs -------------------------------------------------------------------------------

    // A tab of the user's browser in the app. `light` and `dark` are its colours when it shows so.
    bool OpenBrowserTab(const std::string& url, const ui::CustomTabsOptions& options = {}, std::optional<ui::CustomTabColorSchemeParams> light = std::nullopt,
                        std::optional<ui::CustomTabColorSchemeParams> dark = std::nullopt);
    // A browser that has them; nothing when no browser does. The user's own one if it does, else the first of
    // `packages`; ignoreDefault: not the user's own.
    std::optional<std::string> BrowserPackage(const std::vector<std::string>& packages = {}, bool ignoreDefault = false);
    // What the browser of that package can do: tabs that forget the user afterwards, tabs on a chosen network,
    // and SignInPage's own kind of tab.
    bool BrowserHasPrivateTabs(const std::string& packageName);
    bool BrowserHasNetworkChoice(const std::string& packageName);
    bool BrowserHasSignInTabs(const std::string& packageName);
    // Where a tab is on the screen, in px. state: CustomTabsCallback.ACTIVITY_LAYOUT_STATE_* (0 unknown, 1 sheet
    // at the bottom, 2 that at its largest, 3 at the side, 4 that at its largest, 5 full screen).
    struct BrowserTabPlace {
        int left = 0, top = 0, right = 0, bottom = 0;
        int state = 0;
    };

    // What happens in the tabs of a BrowserSession.
    struct BrowserEvents {
        kiln::Function<void(int event)> onNavigation;            // CustomTabsCallback: 1 started, 2 finished, 3 failed, 4 aborted, 5 shown, 6 hidden
        kiln::Function<void()> onMinimized, onRestored;
        kiln::Function<void(int height, int width)> onResized;   // px
        kiln::Function<void()> onMessagesReady;                  // after RequestMessages
        kiln::Function<void(const std::string& message)> onMessage;
        kiln::Function<void(int relation, const std::string& origin, bool valid)> onRelationChecked;
        kiln::Function<void(bool up)> onScroll;                  // these three when the browser tells of them
        kiln::Function<void(int percent)> onScrolledTo;          // the furthest
        kiln::Function<void(bool interacted)> onSessionEnded;
        kiln::Function<void()> onWarmedUp;                       // the browser is ready to open pages at once
        kiln::Function<void(const BrowserTabPlace& place)> onPlaced;
        kiln::Function<void(const std::string& name, const ExtraValues& values)> onOther;   // what only this browser tells
    };
    // A connection to the browser while its call is shown: pages open faster, and it tells what happens.
    class BrowserSession : public LongLived {
    public:
        ~BrowserSession();
        // Whether the rest does something. Content that asks runs again when it changes.
        bool IsConnected() const { return connected.Get(); }
        // The user will probably open it.
        bool MayOpen(const std::string& url);
        // Or one of these, the likeliest first.
        bool MayOpenOneOf(const std::vector<std::string>& urls);
        bool Open(const std::string& url, const ui::CustomTabsOptions& options = {}, std::optional<ui::CustomTabColorSchemeParams> light = std::nullopt,
                  std::optional<ui::CustomTabColorSchemeParams> dark = std::nullopt);
        void Prefetch(const std::vector<std::string>& urls, const ui::PrefetchOptions& options = {});
        // Messages with the page of the tab, as `origin`.
        bool RequestMessages(const std::string& origin, std::optional<std::string> targetOrigin = std::nullopt);
        bool PostMessage(const std::string& message);
        // Whether the app and a site belong together: CustomTabsService.RELATION_* (1, 2).
        bool CheckRelation(int relation, const std::string& origin);
        // Changes the button of the open tab.
        bool SetActionButton(const ui::CustomTabIcon& icon, const std::string& description);
        bool SetToolbarItem(int id, const ui::CustomTabIcon& icon, const std::string& description);
        // Opens the app at this link when the user swipes up on the tab's lower bar; none: no longer.
        bool SetSwipeUpLink(std::optional<std::string> deepLink);
        // Gives the browser a file of the app's. purpose: CustomTabsService.FILE_PURPOSE_* (1: a splash picture).
        bool GiveFile(const std::string& uri, int purpose = 1);
        // Something only this browser knows, and its answer.
        std::optional<ExtraValues> Command(const std::string& name, const std::vector<Extra>& values = {});
        std::optional<std::string> Package() const { return client ? std::optional(client->PackageName()) : std::nullopt; }
        KILN_INTERNAL void Connect(const std::string& packageName);
        KILN_INTERNAL void Disconnect();
        KILN_INTERNAL std::shared_ptr<BrowserEvents> events = std::make_shared<BrowserEvents>();
        KILN_INTERNAL std::shared_ptr<ui::CustomTabsSession> session;
        KILN_INTERNAL std::shared_ptr<ui::CustomTabsClient> client;
        KILN_INTERNAL int binding = 0;
        KILN_INTERNAL rt::State<bool> connected{ false };
    };
    // `packageName`: BrowserPackage when empty.
    BrowserSession& RememberBrowserSession(BrowserEvents events = {}, const std::string& packageName = {}, rt::Key key = {});

    // --- Signing in with a page -------------------------------------------------------------------------

    // Signs in on a web page that ends at an address of the app's: "myapp" (its scheme), or an https
    // address the app owns.
    class SignInPage : public LongLived {
    public:
        bool OpenForScheme(const std::string& url, const std::string& scheme, const AuthTabOptions& options = {});
        bool OpenForAddress(const std::string& url, const std::string& host, const std::string& path, const AuthTabOptions& options = {});
        // Its colours when it shows light, and dark.
        void SetColors(std::optional<AuthTabColorSchemeParams> light, std::optional<AuthTabColorSchemeParams> dark);
        KILN_INTERNAL std::optional<AuthTabColorSchemeParams> light, dark;
        KILN_INTERNAL std::optional<ActivityResultLauncher<AuthTabRequest, AuthResult>> launcher;
    };
    // `result`: AuthTabIntent.RESULT_* (-1 OK, 0 closed, 2 not verified, 3 took too long). `address`: where it ended.
    SignInPage& RememberSignInPage(kiln::Function<void(int result, const std::optional<std::string>& address)> onResult, rt::Key key = {});

    // --- Passkeys and saved passwords ----------------------------------------------------------------------

    // A way to sign in that is neither, such as a Google account: the library's option, by its keys.
    struct OtherCredentialOption {
        std::string type;
        std::vector<Extra> requestData, candidateQueryData;
        bool isSystemProviderRequired = false;
    };
    struct CredentialsWanted {
        bool password = false;
        std::vector<std::string> passwordUserIds;         // only of these
        std::optional<std::string> passkeyJson;           // the server's request, for a passkey
        std::vector<std::uint8_t> passkeyClientDataHash;
        std::vector<OtherCredentialOption> others;
        std::optional<std::string> origin;                // for browsers
        bool preferImmediatelyAvailable = false;          // an error instead of a screen that offers other devices
        bool preferIdentityDocuments = false;             // the screen made for identity documents
    };
    // How a credential is saved.
    struct CredentialSaving {
        std::optional<std::string> origin;                // for browsers
        bool preferImmediatelyAvailable = false;
        bool automatic = false;                           // without asking, when the user allowed that
        bool afterPassword = false;                       // a passkey: quietly, just after they signed in with a password
        std::optional<std::string> preferredProvider;     // the package offered first
        std::vector<std::uint8_t> clientDataHash;         // a passkey's
    };
    // One that is neither a password nor a passkey: the library's, by its keys.
    struct OtherCredential {
        std::string type;
        std::vector<Extra> data, candidateQueryData;
        std::string userId;                               // shown
        std::optional<std::string> userDisplayName;
        bool isSystemProviderRequired = false;
    };
    // The credential, or why there is none.
    class CredentialAnswer {
    public:
        bool IsOk() const { return errorType.empty(); }
        std::string Kind() const { return credential.type; }        // Credential.TYPE_*
        std::optional<std::string> UserId() const { return Text(ui::credentials::kBundleKeyId); }
        std::optional<std::string> Password() const { return Text(ui::credentials::kBundleKeyPassword); }
        // For the server.
        std::optional<std::string> PasskeyJson() const;
        std::optional<std::string> Text(const std::string& name) const;
        std::string ErrorType() const { return errorType; }        // CreateCredentialException.TYPE_*, GetCredentialException.TYPE_*
        std::string ErrorMessage() const { return errorMessage; }
        KILN_INTERNAL ui::Credential credential;
        KILN_INTERNAL std::string errorType, errorMessage;
    };
    class CredentialManager : public LongLived {
    public:
        // Lets the user choose one.
        rt::Task<CredentialAnswer> Get(CredentialsWanted wanted);
        rt::Task<CredentialAnswer> SavePassword(std::string userId, std::string password, CredentialSaving how = {});
        // `json`: the server's request.
        rt::Task<CredentialAnswer> CreatePasskey(std::string json, CredentialSaving how = {});
        rt::Task<CredentialAnswer> SaveOther(OtherCredential credential, CredentialSaving how = {});
        // The user signed out: nothing is chosen for them next time.
        rt::Task<> Clear();
    };
    CredentialManager& RememberCredentialManager(rt::Key key = {});

}

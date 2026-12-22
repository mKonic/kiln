// Work that takes longer than a job may (WorkManager's SystemForegroundDispatcher). By itself, so that
// an app without such work has nothing of it.
#include "kiln/work/Work.h"
#include "kiln/Log.h"
#include "kiln/PlatformPart.h"
#include "kiln/ui/Notifications.h"

#include <map>

namespace kiln::work {

    namespace {
        // Where there is no such service (the desktop): only what is shown.
        ForegroundHost Shown() {
            auto shown = std::make_shared<std::map<std::string, std::pair<int, std::string>>>();
            return {
                .show = [shown](const WorkSpec& s, const ui::Notification& n, ForegroundServiceType) {
                    ui::Notify(n);
                    (*shown)[s.id] = { n.id, n.tag };
                    return true;
                },
                .ended = [shown](const std::string& id) {
                    if (const auto it = shown->find(id); it != shown->end()) {
                        ui::CancelNotification(it->second.first, it->second.second);
                        shown->erase(it);
                    }
                },
            };
        }
        ForegroundHost& Host() {
            KILN_PLATFORM_PART(long_work);
            static ForegroundHost h = Shown();
            return h;
        }
    }

    void SetForegroundHost(ForegroundHost host) { Host() = host.show ? std::move(host) : Shown(); }

    bool WorkContext::SetForeground(const ui::Notification& notification, ForegroundServiceType type) const {
        // Allowed first: a run that is not in the foreground ends with its job.
        const std::optional<WorkInfo> info = GetWorkInfoById(id);
        if (!info || info->state != WorkInfo::State::Running) {
            log::Warn("kiln", "work: {} has ended; it cannot run in the foreground", id);
            return false;
        }
        WorkSpec spec;
        spec.id = id;
        spec.request.constraints = info->constraints;
        if (!Host().show(spec, notification, type)) return false;
        return detail::RunInForeground(id, [id = id] { if (Host().ended) Host().ended(id); }) != nullptr;
    }

}

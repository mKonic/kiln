#pragma once

// The platform's side of what not every app uses: the media engine, the camera, speech... The code
// that needs a part names it where it reads the part's host, and the part is installed the first
// time that runs. Nothing else refers to it, so the linker leaves it out of an app that never does.
#ifdef __ANDROID__

#include <atomic>
#include <mutex>

// platform/android/jni. Weak: a program without kiln's Android host has no such parts.
extern "C" {
    [[gnu::weak]] void kiln_part_biometric();
    [[gnu::weak]] void kiln_part_camera();
    [[gnu::weak]] void kiln_part_content();
    [[gnu::weak]] void kiln_part_credentials();
    [[gnu::weak]] void kiln_part_custom_tabs();
    [[gnu::weak]] void kiln_part_date_format();
    [[gnu::weak]] void kiln_part_documents();
    [[gnu::weak]] void kiln_part_http();
    [[gnu::weak]] void kiln_part_image_decoder();
    [[gnu::weak]] void kiln_part_image_memory();
    [[gnu::weak]] void kiln_part_locales();
    [[gnu::weak]] void kiln_part_location();
    [[gnu::weak]] void kiln_part_long_work();
    [[gnu::weak]] void kiln_part_media();
    [[gnu::weak]] void kiln_part_media_session();
    [[gnu::weak]] void kiln_part_network_type();
    [[gnu::weak]] void kiln_part_night_mode();
    [[gnu::weak]] void kiln_part_offline_drm();
    [[gnu::weak]] void kiln_part_packages();
    [[gnu::weak]] void kiln_part_picture_in_picture();
    [[gnu::weak]] void kiln_part_security();
    [[gnu::weak]] void kiln_part_sensors();
    [[gnu::weak]] void kiln_part_shortcuts();
    [[gnu::weak]] void kiln_part_sounds();
    [[gnu::weak]] void kiln_part_speech();
    [[gnu::weak]] void kiln_part_vibration();
    // Whether there is a Java VM yet to install a part with.
    [[gnu::weak]] bool kiln_parts_ready();

    // Parts the system can call before the app does, in a process it starts for them: installed as
    // the library loads. The names are entries of the list that is read then.
    using KilnStartPart = void (*)();
    [[gnu::weak, gnu::section("kiln_start_parts")]] extern const KilnStartPart kiln_start_alarms;
    [[gnu::weak, gnu::section("kiln_start_parts")]] extern const KilnStartPart kiln_start_notifications;
    [[gnu::weak, gnu::section("kiln_start_parts")]] extern const KilnStartPart kiln_start_widgets;
    [[gnu::weak, gnu::section("kiln_start_parts")]] extern const KilnStartPart kiln_start_work;
}

namespace kiln::detail {
    template<void (*Install)()>
    void NeedPlatformPart() {
        static std::atomic<bool> installed{ false };
        if (installed.load(std::memory_order_acquire)) return;
        // Code of the app's that runs as its library loads, before JNI_OnLoad: the next use installs it.
        if (kiln_parts_ready && !kiln_parts_ready()) return;
        // Installing sets the host, which comes here again.
        static std::recursive_mutex mutex;
        static bool installing = false;
        std::lock_guard lock(mutex);
        if (installing) return;
        installing = true;
        if (Install) Install();
        installed.store(true, std::memory_order_release);
    }
}
#define KILN_PLATFORM_PART(name) ::kiln::detail::NeedPlatformPart<&kiln_part_##name>()
// Only names the entry, which keeps it, and so the part, in the app.
#define KILN_PLATFORM_PART_AT_START(name) __asm__ volatile("" : : "r"(&kiln_start_##name))
// In the platform's code: the entry itself.
#define KILN_START_PART(name, install) \
    extern "C" const KilnStartPart kiln_start_##name = install

#else
#define KILN_PLATFORM_PART(name) static_cast<void>(0)
#define KILN_PLATFORM_PART_AT_START(name) static_cast<void>(0)
#endif

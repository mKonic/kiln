# Known limits

What kiln 0.1.0 does not do, or what nobody has tried yet.

## Names may change

Until 1.0, names and parameters in C, C++ and Rust may change between versions. Each change is in
the [changelog](https://github.com/mKonic/kiln/releases), with what to write instead. An app keeps
the version it was built with until you run `kiln upgrade`.

## Where you develop

* Linux only. The `kiln` program and the build do not run on Windows or macOS.
* kiln is not on crates.io or Maven Central: apps are built with a clone of this repository.

## Where apps run

* Android 12 (API 31) and newer, on 64-bit CPUs with Vulkan 1.1. Older and 32-bit devices are not supported.
* The desktop window is for development and tests. Notifications, media sessions, widgets, the
  camera, speech, passkeys and other parts of Android do nothing there. All text is in one font of the computer's
  (Roboto or Noto Sans when it is there), so fonts look right on Android only.
* Text on the desktop also ignores skew, font features, line height style, hyphens, text direction and font padding.
* A clip of a live stream counts its positions from the stream's window, which moves on.

## Not tried on real hardware

These are written and tested against simulated devices, but nobody has reported them on a real one:

* **Camera:** all of it. Preview, photos, video recording, zoom, focus, exposure, torch, flash and effects ran on the
  Android emulator's cameras only. Those have no HDR or 10-bit video, Ultra HDR, RAW photos, extensions (night, bokeh,
  face retouch), low-light boost or several lenses in one camera, so there only the answer "not available" was seen.
* **Protected video:** Widevine L1.
* **Passkeys:** creating one and signing in with it. Both need a website that names the app. Saved
  passwords work.
* **Folding phones:** folds and hinges come from made-up data.

If you have a device that can do one of them, a [report](https://github.com/mKonic/kiln/issues) of
how it went is welcome.

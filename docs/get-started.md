# Set up and run a sample

This page sets up a Linux machine to build kiln, runs a sample on an Android device, and
runs the same sample in a desktop window.

## Requirements

**Device**

* Android 12 (API 31) or newer
* A 64-bit CPU (arm64-v8a or x86_64)
* Vulkan 1.1

The Android Emulator works too, with an x86_64 system image.

**Build machine**

* Linux, with Git and curl. Arch Linux is what kiln is developed and tested on.

`kiln doctor`, below, says what else to install, with the commands: CMake 3.24 and Ninja, Python 3, `glslc`, a
JDK (17 or newer), the Android SDK (platform 37) and NDK r30. For desktop windows and tests it is also Clang and
LLD (19 or newer) and a few libraries, and for apps in Rust, [Rust](https://rustup.rs) with Android's targets.

## Get the source

Clone the release (it uses Git submodules):

```sh
git clone --recurse-submodules --branch v0.1.0 https://github.com/mKonic/kiln.git
cd kiln
```

Put the `kiln` program on your `PATH`, for example in your shell's startup file:

```sh
export PATH="$PWD/bin:$PATH"
```

The first use downloads the program, and the first build of an app downloads kiln's compiled parts.
There are downloads for both Android CPUs with NDK r30, and for desktop windows on Arch Linux. Where
none fits, such as on another distribution or with a kiln you changed, kiln is compiled on your computer,
which takes some minutes the first time. `KILN_READY=off` always compiles.

`kiln upgrade` brings the folder to the newest version later. See [Known limits](limits.md) for what
to expect of 0.1.0.

## Check the setup

```sh
kiln doctor
```

This checks each thing kiln needs, and prints the commands that install what is missing. Run it
again afterwards: it ends with "Ready to build."

Android's SDK manager is in the [command line tools](https://developer.android.com/studio#command-line-tools-only),
and Android Studio has it too. kiln uses the SDK in `~/Android/Sdk` and the NDK in `/opt/android-ndk`, or else
the newest in the SDK. If yours are elsewhere, set `KILN_SDK` (or `ANDROID_HOME`) and `KILN_NDK` (or
`ANDROID_NDK_ROOT`) to their folders.

## Run a sample on a device

Connect a device with USB debugging on, then:

```sh
kiln run gallery
```

This builds the gallery for the device's CPU, packs an APK, installs it, starts it and shows
its log. `kiln samples` lists the other samples. With more than one device attached, choose
one that `kiln devices` lists:

```sh
kiln run gallery -d emulator-5554
```

## Run a sample on the desktop

The samples also run on Linux, in a desktop window:

```sh
kiln run gallery -d desktop
```

On the desktop, text is shaped with HarfBuzz and FreeType, so it is close to Android's
but not identical. Platform services such as the keyboard, accessibility and autofill
exist only on Android.

## Next

* [Write your first app](first-app.md)

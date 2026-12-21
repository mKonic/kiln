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

* Linux
* CMake 3.24 or newer, and Ninja
* The Android NDK r30 and the Android SDK (platform 36, build tools, platform tools)
* JDK 17 or newer
* `glslc`, from the Vulkan SDK or the `shaderc` package
* Python 3
* Rust, for the `kiln` program

For the desktop window and tests, also install Clang and LLD 19 or newer, and the development packages for GLFW, HarfBuzz,
FreeType, libpng, libjpeg, libcurl and the Vulkan loader.

## Get the source

kiln has no prebuilt packages: apps are built together with kiln from source. kiln has no releases yet, so clone `master` (it uses Git submodules):

```sh
git clone --recurse-submodules https://github.com/mKonic/kiln.git
cd kiln
```

Put the `kiln` program on your `PATH`, for example in your shell's startup file. It is
written in [Rust](https://rustup.rs) and builds itself the first time it runs:

```sh
export PATH="$PWD/bin:$PATH"
```

`kiln upgrade` brings the folder to the newest version later. The next build then rebuilds
kiln with your apps.

## Check the setup

```sh
kiln doctor
```

This checks each thing kiln needs, and says how to get what is missing. kiln looks for the
NDK in `/opt/android-ndk` and the SDK in `~/Android/Sdk`. If yours are elsewhere, set these
variables:

| Variable | Default |
|---|---|
| `KILN_NDK` (or `ANDROID_NDK_ROOT`) | `/opt/android-ndk` |
| `KILN_SDK` (or `ANDROID_HOME`) | `~/Android/Sdk` |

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

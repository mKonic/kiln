# Using other libraries

An app can use libraries of four kinds. Which one to take depends on where the library comes from:

| The library | Where it goes |
|---|---|
| Android's, from Maven (OkHttp, Room, Firebase, Play services) | [Gradle, behind a Kotlin interface](#libraries-from-maven) |
| C or C++, as source | [CMake](#c-and-c-libraries) |
| C or C++, as a finished `.so` or `.a` | [CMake, as an imported library](#finished-libraries) |
| A Rust crate | [Cargo](#rust-crates) |

kiln brings [the network](data.md), a database, pictures, media and the camera itself, so an app
often needs none. To have kiln's own requests go through another library,
[give it your web engine](#a-web-engine-of-your-own).

## Libraries from Maven

`kiln create notes --jvm` makes an app with a Gradle build; with `--rust --jvm` its native side is in
Rust. The library is a line in `build.gradle.kts`:

```kotlin
dependencies {
    implementation("com.squareup.okhttp3:okhttp:4.12.0")
}
```

Native code cannot call a Java class by itself. Declare what the app needs of it as a Kotlin
interface, and implement that with the library:

```kotlin
import dev.kiln.bridge.CalledFromCpp
import okhttp3.HttpUrl.Companion.toHttpUrl

@CalledFromCpp
interface Addresses {
    fun host(address: String): String
}

class OkHttpAddresses : Addresses {
    override fun host(address: String): String = address.toHttpUrl().host
}

class App : Application() {
    override fun onCreate() {
        super.onCreate()
        AddressesCpp.register(OkHttpAddresses())
    }
}
```

When the app builds, `tools/gen-jvm` writes the native half in the app's language. In Rust, `build.rs`
calls `kiln_build::bridge()` and the module comes in with a line:

<!-- check: skip -->
```rust
kiln::bridge!(mod kotlin);

fn host(address: &str) -> Option<String> {
    kotlin::Addresses::get()?.host(address).ok()
}
```

In C++:

<!-- check: skip -->
```cpp
#include "kiln_bridge.h"

std::string Host(std::string address) {
    auto addresses = com::example::notes::Addresses::Get();
    return addresses ? addresses->Host(address) : "";
}
```

In C, when all the app's `SOURCES` are `.c` files:

<!-- check: skip -->
```c
#include "kiln_bridge_c.h"

const char* host(const char* address) {
    const char* host = NULL;
    if (!notes_addresses_host(address, &host)) return notes_error();   /* a Kotlin exception */
    return host;   /* until the next call from this thread */
}
```

[Calling Kotlin and Java](android.md#calling-kotlin-and-java) has the rest: types, `suspend`
functions, exceptions, and native code that Kotlin calls. The desktop has no Kotlin, so there `get`
gives nothing, and an app that also runs on the desktop needs an answer for that.

## C and C++ libraries

`CMakeLists.txt` is ordinary CMake. Add the library above `kiln_add_app` and name its target in
`LIBS`:

```cmake
include(FetchContent)
FetchContent_Declare(fmt URL https://github.com/fmtlib/fmt/archive/refs/tags/12.1.0.tar.gz)
FetchContent_MakeAvailable(fmt)

kiln_add_app(notes
    SOURCES src/main.cpp
    LIBS kiln_material3 fmt::fmt
)
```

It is built with the app for each processor type and for the desktop. `add_subdirectory` does the
same for a copy in the app's folder. `find_package` finds what this computer has installed, which is
for the desktop only.

An app in Rust can have them as well: `kiln_add_app(notes RUST LIBS fmt::fmt)`, with `SOURCES` for
C or C++ files of its own.

### Finished libraries

A library that comes as a file for each processor type is an imported target:

```cmake
add_library(tide SHARED IMPORTED)
set_target_properties(tide PROPERTIES
    IMPORTED_LOCATION ${CMAKE_CURRENT_SOURCE_DIR}/tide/libs/${ANDROID_ABI}/libtide.so
    INTERFACE_INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}/tide/include)

kiln_add_app(notes SOURCES src/main.cpp LIBS kiln_material3 tide)
```

A shared library goes into the APK beside the app's own. Use `STATIC` for a `.a`.

* `ANDROID_ABI` is `arm64-v8a` for phones and `x86_64` for the emulator; it is empty on the desktop.
* Android 15 and later can use 16 KB memory pages, so the `.so` must be linked for them
  (`-Wl,-z,max-page-size=16384`).
* A shared library written in C++ often needs the NDK's `libc++_shared.so`, and `kiln` packs it when
  one does. An app with a Gradle build has to bring it: copy it to `src/main/jniLibs/arm64-v8a/` and
  `src/main/jniLibs/x86_64/`.
* The app has a C++ library of its own inside, so pass such a library plain C types, not
  `std::string`.

## Rust crates

Add the crate to `Cargo.toml` as in any package:

```toml
[dependencies]
semver = "1"
zstd = "0.13"
```

Crates that build C code (`zstd` here) get the NDK's compiler for Android. Crates that need an async
runtime can start their own on a thread; [`background_start`](c-api.md) and `post` bring what they
find back to the main thread, where states are set.

## A web engine of your own

Everything kiln takes from the web goes through one engine: requests, pictures and media. It is the
system's `HttpEngine` on Android and libcurl on the desktop. An app can put another library in its
place, in Rust with `http_set_engine`:

<!-- prelude: mod client { pub struct Answer { pub status: i32, pub headers: Vec<(String, String)>, pub body: Vec<Vec<u8>> } pub fn send(_: &str, _: &str, _: Vec<(String, String)>, _: &[u8]) -> Result<Answer, String> { unimplemented!() } } -->
```rust
fn use_my_client() {
    http_set_engine(|x| {
        let headers = x.header_names().into_iter().zip(x.header_values()).collect();
        match client::send(&x.method(), &x.url(), headers, &x.body_bytes()) {
            Ok(answer) => {
                for (name, value) in &answer.headers { x.add_header(name, value) }
                x.respond(answer.status);
                for part in &answer.body { if !x.write_body(part) { break } }
            }
            Err(e) => x.fail("Io", e),
        }
    });
}
```

In C++ it is a `net::HttpEngine`:

```cpp
#include <kiln/net/Http.h>
using namespace kiln;

struct MyClient final : net::HttpEngine {
    net::HttpResponse Execute(const net::HttpRequest& request, net::HttpCall& call) override {
        if (request.method != "GET") throw net::HttpError(net::HttpError::Kind::Io, "only GET");
        net::HttpResponse answer;
        answer.status = 200;
        answer.url = request.url;
        answer.body = "...";
        return answer;
    }
};
void UseMyClient() { net::SetHttpEngine(std::make_shared<MyClient>()); }
```

And in C, or with `kpp::http_set_engine` in kiln++:

```c
#include <kiln/kiln_platform.h>

static void my_engine(void* user, kiln_http_exchange* x) {
    (void)user;
    const uint8_t body[] = "...";
    kiln_http_exchange_add_header(x, "Content-Type", "text/plain");
    kiln_http_exchange_respond(x, 200, "OK");
    kiln_http_exchange_write_body(x, body, sizeof body - 1);
}
void use_my_engine(void) {
    kiln_http_set_engine((kiln_fn_http_exchange){ .call = my_engine });
}
```

* The engine runs on background threads, for several requests at once, and returns when the answer
  is complete.
* It makes one exchange. Turn off the library's own redirects: kiln follows them, the same with
  every engine.
* The body it gives is unpacked, not gzip.
* `write_body` is false when nobody wants more, as after the request was stopped. A C++ engine
  looks at `call.Cancelled()`, and gives parts to `call.bodySink` when that is set (media does) and
  `request.responseFile` when there is one.
* `fail` takes the words of `HttpResponse::problem`: `UnknownHost`, `Connect`, `Timeout`, `Tls`,
  `Cleartext`, `Permission`, `InvalidUrl`, `TooManyRedirects` or `Io`.
* An engine without a function, or `http_reset_engine` in Rust, brings the platform's back.

### OkHttp as the engine

This is [a library from Maven](#libraries-from-maven) with an interface that hands the body over in
parts, so a big download is never in memory as a whole. In Kotlin:

```kotlin
import dev.kiln.bridge.CalledFromCpp
import dev.kiln.bridge.CppStruct
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody.Companion.toRequestBody
import okhttp3.Response
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.atomic.AtomicLong

@CppStruct
data class Answer(val id: Long, val status: Int, val message: String, val names: List<String>, val values: List<String>)

@CalledFromCpp
interface Web {
    fun open(method: String, url: String, names: List<String>, values: List<String>, body: ByteArray): Answer
    /** The next part of the body; empty at its end. */
    fun read(id: Long): ByteArray
    fun close(id: Long)
}

class OkHttpWeb : Web {
    private val client = OkHttpClient.Builder().followRedirects(false).followSslRedirects(false).build()
    private val open = ConcurrentHashMap<Long, Response>()
    private val last = AtomicLong()

    override fun open(method: String, url: String, names: List<String>, values: List<String>, body: ByteArray): Answer {
        val sent = if (body.isNotEmpty() || method in setOf("POST", "PUT", "PATCH")) body.toRequestBody() else null
        val request = Request.Builder().url(url).method(method, sent)
        for ((name, value) in names.zip(values)) request.addHeader(name, value)
        val response = client.newCall(request.build()).execute()
        val id = last.incrementAndGet()
        open[id] = response
        return Answer(id, response.code, response.message, response.headers.map { it.first }, response.headers.map { it.second })
    }
    override fun read(id: Long): ByteArray {
        val source = open.getValue(id).body!!.source()
        return if (source.request(1)) source.buffer.readByteArray() else ByteArray(0)
    }
    override fun close(id: Long) { open.remove(id)?.close() }
}
```

`WebCpp.register(OkHttpWeb())` in `App.onCreate` makes it known, and the app hands it to kiln when it
loads:

<!-- check: skip -->
```rust
kiln::on_load!(|| http_set_engine(|x| {
    let Some(web) = kotlin::Web::get() else { return x.fail("Io", "no Web") };
    let answer = match web.open(&x.method(), &x.url(), &x.header_names(), &x.header_values(), &x.body_bytes()) {
        Ok(answer) => answer,
        Err(e) => return x.fail(if e.message().contains("UnknownHost") { "UnknownHost" } else { "Io" }, e),
    };
    for (name, value) in answer.names.iter().zip(&answer.values) { x.add_header(name, value) }
    x.respond_with(answer.status, &answer.message);
    loop {
        match web.read(answer.id) {
            Ok(part) if part.is_empty() => break,
            Ok(part) => if !x.write_body(&part) { break },
            Err(e) => { x.fail("Io", e); break }
        }
    }
    let _ = web.close(answer.id);
}));
```

package {{package}}

import android.app.Application
import dev.kiln.bridge.CalledFromCpp
import okhttp3.HttpUrl.Companion.toHttpUrl

/** Kotlin that Rust calls: src/lib.rs has it as kotlin::Addresses. */
@CalledFromCpp
interface Addresses {
    fun host(address: String): String
}

/** With a Maven dependency (OkHttp, in build.gradle.kts). */
class OkHttpAddresses : Addresses {
    override fun host(address: String): String = address.toHttpUrl().host
}

class App : Application() {
    override fun onCreate() {
        super.onCreate()
        AddressesCpp.register(OkHttpAddresses())
    }
}

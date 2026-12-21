package {{package}}

import android.app.Application
import android.util.Log
import okhttp3.HttpUrl.Companion.toHttpUrl

/** The app's own JVM code: here an Application that uses a Maven dependency (OkHttp). */
class App : Application() {
    override fun onCreate() {
        super.onCreate()
        val url = "https://example.com/notes?page=2".toHttpUrl()
        Log.i("{{name}}", "Kotlin and OkHttp are in: ${url.host} page ${url.queryParameter("page")}")
    }
}

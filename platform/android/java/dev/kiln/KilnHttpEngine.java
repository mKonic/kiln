package dev.kiln;

import android.Manifest;
import android.annotation.SuppressLint;
import android.content.Context;
import android.content.pm.PackageManager;
import android.net.http.HttpEngine;
import android.net.http.HttpException;
import android.net.http.NetworkException;
import android.net.http.UploadDataProvider;
import android.net.http.UploadDataSink;
import android.net.http.UrlRequest;
import android.net.http.UrlResponseInfo;
import android.os.Build;
import android.os.SystemClock;
import android.os.ext.SdkExtensions;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.nio.ByteBuffer;
import java.nio.channels.FileChannel;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

/**
 * net::Fetch through the platform's HttpEngine, where it has one: HTTP/2 and HTTP/3, and a
 * connection over IPv4 when IPv6 does not answer (HttpURLConnection waits out the whole connect
 * timeout on each address first). KilnHttp.execute's arguments and result.
 * Used only when available().
 */
@SuppressLint("NewApi")
final class KilnHttpEngine implements UrlRequest.Callback {
    private static final ConcurrentHashMap<Long, UrlRequest> sCalls = new ConcurrentHashMap<>();
    private static HttpEngine sEngine;

    /**
     * Android 14, or an older one whose system modules were updated. The engine asks for the network's
     * state on a thread of its own, which ends an app that may not know it.
     */
    static boolean available() {
        return (Build.VERSION.SDK_INT >= 34 || SdkExtensions.getExtensionVersion(Build.VERSION_CODES.S) >= 7)
                && KilnApp.context().checkSelfPermission(Manifest.permission.ACCESS_NETWORK_STATE) == PackageManager.PERMISSION_GRANTED;
    }

    private static synchronized HttpEngine engine(Context context) {
        if (sEngine == null) {
            HttpEngine.Builder builder = new HttpEngine.Builder(context).setEnableHttpCache(HttpEngine.Builder.HTTP_CACHE_DISABLED, 0).setEnableBrotli(false);
            String agent = System.getProperty("http.agent");   // HttpURLConnection's
            if (agent != null) builder.setUserAgent(agent);
            sEngine = builder.build();
        }
        return sEngine;
    }

    /** False when the call is not one of these. */
    static boolean cancel(long call) {
        UrlRequest request = sCalls.get(call);
        if (request != null) request.cancel();
        return request != null;
    }

    // Everything runs on the thread that called execute: the engine's callbacks wait here.
    private final LinkedBlockingQueue<Runnable> mWork = new LinkedBlockingQueue<>();
    private final long mCall;
    private final String mResponseFile;
    private final boolean mStream;
    private UrlResponseInfo mInfo;
    private OutputStream mOut;
    private final byte[] mBytes = new byte[16384];
    private long mReceived, mLength = -1, mDecodedLength = -1;
    private boolean mEnded;
    private Object[] mError;

    private KilnHttpEngine(long call, String responseFile, boolean stream) {
        mCall = call;
        mResponseFile = responseFile;
        mStream = stream;
    }

    static Object[] execute(long call, String method, String url, String[] headers, byte[] body, String bodyFile,
                            String responseFile, int connectTimeoutMs, int readTimeoutMs, boolean streamResponse) throws IOException {
        Context context = KilnApp.context();
        if (context.checkSelfPermission(Manifest.permission.INTERNET) != PackageManager.PERMISSION_GRANTED) {
            return error("Permission", "android.permission.INTERNET is missing");
        }
        KilnHttpEngine self = new KilnHttpEngine(call, responseFile, streamResponse);
        // One exchange: net::Fetch follows redirects and retries.
        UrlRequest.Builder builder = engine(context.getApplicationContext()).newUrlRequestBuilder(url, self.mWork::add, self).setHttpMethod(method);
        boolean typed = false;
        for (int i = 0; i + 1 < headers.length; i += 2) {
            typed |= "Content-Type".equalsIgnoreCase(headers[i]);
            // The body's own length is sent.
            if (!"Content-Length".equalsIgnoreCase(headers[i])) builder.addHeader(headers[i], headers[i + 1]);
        }
        if (body != null || bodyFile != null) {
            if (!typed) builder.addHeader("Content-Type", "application/x-www-form-urlencoded");
            builder.setUploadDataProvider(body != null ? new Bytes(body) : new Contents(new File(bodyFile)), self.mWork::add);
        }
        UrlRequest request = builder.build();
        sCalls.put(call, request);
        try {
            request.start();
            return self.run(request, connectTimeoutMs, readTimeoutMs);
        } finally {
            sCalls.remove(call);
            if (self.mOut != null) self.mOut.close();
        }
    }

    private Object[] run(UrlRequest request, int connectTimeoutMs, int readTimeoutMs) throws IOException {
        long started = SystemClock.elapsedRealtime();
        long[] sent = { 0 };   // when the request was seen to be on its way, waiting for the response
        long look = 20;        // the engine says how far it is only when asked
        try {
            while (!mEnded && mError == null) {
                boolean responded = mInfo != null;
                long wait = responded ? readTimeoutMs : sent[0] == 0 ? look : readTimeoutMs > 0 ? Math.max(1, sent[0] + readTimeoutMs - SystemClock.elapsedRealtime()) : 0;
                Runnable work = wait > 0 ? mWork.poll(wait, TimeUnit.MILLISECONDS) : mWork.take();
                if (work != null) {
                    work.run();
                } else if (responded || sent[0] != 0) {
                    mError = error("Timeout", (responded ? "no data for " : "no response for ") + readTimeoutMs + " ms");
                } else {
                    look = Math.min(look * 2, 500);
                    request.getStatus(new UrlRequest.StatusListener() {
                        @Override public void onStatus(int status) {
                            long now = SystemClock.elapsedRealtime();
                            if (status >= UrlRequest.Status.WAITING_FOR_RESPONSE) {
                                sent[0] = now;
                            } else if (status < UrlRequest.Status.SENDING_REQUEST && connectTimeoutMs > 0 && now - started >= connectTimeoutMs && mInfo == null) {
                                mError = error("Timeout", "no connection after " + connectTimeoutMs + " ms");
                            }
                        }
                    });
                }
            }
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            mError = error("Cancelled", "interrupted");
        }
        if (!mEnded) {
            // The engine closes the body and lets go of the call before this returns.
            request.cancel();
            try {
                for (long until = SystemClock.elapsedRealtime() + 2000, left; !mEnded && (left = until - SystemClock.elapsedRealtime()) > 0; ) {
                    Runnable work = mWork.poll(left, TimeUnit.MILLISECONDS);
                    if (work != null) work.run();
                }
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
            }
        }
        if (mError != null) return mError;
        if (mInfo == null) return error("Io", "no response");
        String message = mInfo.getHttpStatusText();
        return new Object[] { null, mInfo.getHttpStatusCode(), message == null ? "" : message, fields(mInfo),
                              mOut instanceof ByteArrayOutputStream ? ((ByteArrayOutputStream) mOut).toByteArray() : new byte[0], mInfo.getUrl() };
    }

    private static Object[] error(String kind, String message) { return new Object[] { kind, message }; }

    private static String[] fields(UrlResponseInfo info) {
        List<String> fields = new ArrayList<>();
        for (Map.Entry<String, String> e : info.getHeaders().getAsList()) {
            // The body is already decoded.
            if (decoded(info) && ("Content-Encoding".equalsIgnoreCase(e.getKey()) || "Content-Length".equalsIgnoreCase(e.getKey()))) continue;
            fields.add(e.getKey());
            fields.add(e.getValue());
        }
        return fields.toArray(new String[0]);
    }

    private static boolean decoded(UrlResponseInfo info) {
        List<String> encoding = info.getHeaders().getAsMap().get("Content-Encoding");
        return encoding != null && !encoding.isEmpty() && !"identity".equalsIgnoreCase(encoding.get(0));
    }

    @Override public void onRedirectReceived(UrlRequest request, UrlResponseInfo info, String location) {
        mInfo = info;
        mEnded = true;
        request.cancel();
    }

    @Override public void onResponseStarted(UrlRequest request, UrlResponseInfo info) throws IOException {
        mInfo = info;
        int status = info.getHttpStatusCode();
        if (mStream) KilnHttp.responded(mCall, status, fields(info));
        if (mStream && (status < 200 || status >= 300)) {
            mEnded = true;
            request.cancel();
            return;
        }
        List<String> length = info.getHeaders().getAsMap().get("Content-Length");
        try {
            if (length != null && !length.isEmpty()) mLength = Long.parseLong(length.get(0).trim());
        } catch (NumberFormatException ignored) {
            // Not known, then.
        }
        mDecodedLength = decoded(info) ? -1 : mLength;
        if (!mStream) mOut = mResponseFile != null ? new FileOutputStream(mResponseFile) : new ByteArrayOutputStream();
        request.read(ByteBuffer.allocateDirect(mBytes.length));
    }

    @Override public void onReadCompleted(UrlRequest request, UrlResponseInfo info, ByteBuffer buffer) throws IOException {
        buffer.flip();
        int n = buffer.remaining();
        buffer.get(mBytes, 0, n);
        if (mOut != null) {
            mOut.write(mBytes, 0, n);
        } else if (!KilnHttp.deliverBody(mCall, info.getHttpStatusCode(), mDecodedLength, mBytes, n)) {
            mError = error("Io", "stream consumer stopped");
            return;
        }
        mReceived += n;
        if (!KilnHttp.progress(mCall, mReceived, mDecodedLength)) {
            mError = error("Cancelled", "cancelled");
            return;
        }
        buffer.clear();
        request.read(buffer);
    }

    @Override public void onSucceeded(UrlRequest request, UrlResponseInfo info) { mEnded = true; }

    @Override public void onCanceled(UrlRequest request, UrlResponseInfo info) {
        if (!mEnded && mError == null) mError = error("Cancelled", "cancelled");
        mEnded = true;
    }

    @Override public void onFailed(UrlRequest request, UrlResponseInfo info, HttpException e) {
        mEnded = true;
        if (mError != null) return;
        Throwable cause = e.getCause();
        // A file that could not be read or written, in the callbacks above.
        String message = String.valueOf(cause instanceof IOException && !(cause instanceof HttpException) ? cause.getMessage() : e.getMessage());
        // "Exception in CronetUrlRequest: net::ERR_NAME_NOT_RESOLVED, ErrorCode=1, ..."
        int name = message.indexOf("net::"), end = message.indexOf(',', Math.max(name, 0));
        mError = error(kind(e, message), name < 0 ? message : message.substring(name, end < 0 ? message.length() : end));
    }

    private static String kind(HttpException e, String message) {
        if (message.contains("ERR_CLEARTEXT_NOT_PERMITTED")) return "Cleartext";
        if (message.contains("ERR_CERT_") || message.contains("ERR_SSL_")) return "Tls";
        if (message.contains("ERR_INVALID_URL") || message.contains("ERR_UNKNOWN_URL_SCHEME")) return "InvalidUrl";
        if (!(e instanceof NetworkException)) return "Io";
        switch (((NetworkException) e).getErrorCode()) {
            case NetworkException.ERROR_HOSTNAME_NOT_RESOLVED: return "UnknownHost";
            case NetworkException.ERROR_INTERNET_DISCONNECTED:
            case NetworkException.ERROR_ADDRESS_UNREACHABLE:
            case NetworkException.ERROR_CONNECTION_REFUSED: return "Connect";
            case NetworkException.ERROR_CONNECTION_TIMED_OUT:
            case NetworkException.ERROR_TIMED_OUT: return "Timeout";
            default: return "Io";
        }
    }

    private static final class Bytes extends UploadDataProvider {
        private final ByteBuffer mData;
        Bytes(byte[] data) { mData = ByteBuffer.wrap(data); }
        @Override public long getLength() { return mData.capacity(); }
        @Override public void read(UploadDataSink sink, ByteBuffer to) {
            ByteBuffer part = mData.slice();
            part.limit(Math.min(part.remaining(), to.remaining()));
            mData.position(mData.position() + part.remaining());
            to.put(part);
            sink.onReadSucceeded(false);
        }
        @Override public void rewind(UploadDataSink sink) {
            mData.rewind();
            sink.onRewindSucceeded();
        }
        @Override public void close() {}
    }

    private static final class Contents extends UploadDataProvider {
        private final FileChannel mFile;
        private final long mLength;
        Contents(File file) throws IOException {
            mFile = new FileInputStream(file).getChannel();   // closing the channel closes the file
            mLength = mFile.size();
        }
        @Override public long getLength() { return mLength; }
        @Override public void read(UploadDataSink sink, ByteBuffer to) throws IOException {
            if (mFile.read(to) < 0) throw new IOException("the file became shorter while it was sent");
            sink.onReadSucceeded(false);
        }
        @Override public void rewind(UploadDataSink sink) throws IOException {
            mFile.position(0);
            sink.onRewindSucceeded();
        }
        @Override public void close() throws IOException { mFile.close(); }
    }
}

package dev.kiln;

import android.Manifest;
import android.content.Context;
import android.content.pm.PackageManager;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.os.Handler;
import android.os.Looper;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.ConnectException;
import java.net.HttpURLConnection;
import java.net.Inet6Address;
import java.net.InetAddress;
import java.net.MalformedURLException;
import java.net.NoRouteToHostException;
import java.net.SocketTimeoutException;
import java.net.URL;
import java.net.UnknownHostException;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

import javax.net.ssl.SSLException;

/**
 * kiln's net::Fetch on Android: the platform's HttpEngine (KilnHttpEngine), or HttpURLConnection on
 * a system without it and in an app without ACCESS_NETWORK_STATE, so requests use the platform's TLS and trust
 * store, proxies and the app's network security config. Called on kiln's IO threads. Also the
 * default network's state for net::Connectivity.
 */
final class KilnHttp {
    private static final ConcurrentHashMap<Long, HttpURLConnection> sCalls = new ConcurrentHashMap<>();

    private KilnHttp() {}

    /** Body bytes received so far; false when the call was cancelled. */
    static native boolean progress(long call, long received, long total);
    /** With streamResponse: the answer, before its body. */
    static native void responded(long call, int status, String[] headers);
    static native boolean deliverBody(long call, int status, long total, byte[] bytes, int count);
    private static native void networkChanged(boolean connected, boolean validated, boolean metered, int transport);

    /**
     * Runs the request. Returns { null, status, message, String[] headers (name, value, ...),
     * byte[] body, url } for a response, or { kind, message } when there is none; the kinds are
     * net::HttpError::Kind's names.
     */
    static Object[] execute(long call, String method, String url, String[] headers, byte[] body, String bodyFile,
                            String responseFile, int connectTimeoutMs, int readTimeoutMs, boolean streamResponse) {
        HttpURLConnection connection = null;
        try {
            URL target = new URL(url);
            String protocol = target.getProtocol();
            if (!"http".equals(protocol) && !"https".equals(protocol)) return error("InvalidUrl", "unsupported scheme: " + protocol);
            if (KilnHttpEngine.available()) {
                return KilnHttpEngine.execute(call, method, url, headers, body, bodyFile, responseFile, connectTimeoutMs, readTimeoutMs, streamResponse);
            }
            // HttpURLConnection waits out the connect timeout on each address in turn, IPv6 first:
            // a short wait on each finds the one that answers when IPv6 does not work. When none
            // does, the network is slow and gets the whole timeout.
            boolean quick = (connectTimeoutMs == 0 || connectTimeoutMs > QUICK_CONNECT_MS) && bothFamilies(target.getHost());
            connection = open(call, target, method, headers, body, bodyFile, quick ? QUICK_CONNECT_MS : connectTimeoutMs, readTimeoutMs);
            if (quick) {
                try {
                    connection.connect();
                } catch (SocketTimeoutException e) {
                    if (sCalls.get(call) != connection) return error("Cancelled", "cancelled");
                    connection.disconnect();
                    connection = open(call, target, method, headers, body, bodyFile, connectTimeoutMs, readTimeoutMs);
                }
            }
            if (body != null || bodyFile != null) {
                if (body != null) {
                    try (OutputStream out = connection.getOutputStream()) { out.write(body); }
                } else {
                    try (InputStream in = new FileInputStream(bodyFile); OutputStream out = connection.getOutputStream()) {
                        byte[] buffer = new byte[16384];
                        for (int n; (n = in.read(buffer)) > 0; ) out.write(buffer, 0, n);
                    }
                }
            }
            int status = connection.getResponseCode();
            List<String> fields = new ArrayList<>();
            for (Map.Entry<String, List<String>> e : connection.getHeaderFields().entrySet()) {
                if (e.getKey() == null) continue;   // the status line
                for (String value : e.getValue()) { fields.add(e.getKey()); fields.add(value); }
            }
            if (streamResponse) responded(call, status, fields.toArray(new String[0]));
            long total = connection.getContentLengthLong();
            byte[] bytes = null;
            boolean stream = streamResponse && status >= 200 && status < 300;
            InputStream in = status >= 400 ? connection.getErrorStream() : connection.getInputStream();
            if (in != null) {
                try (InputStream input = in;
                     OutputStream out = stream ? null : responseFile != null && !streamResponse ? new FileOutputStream(responseFile) : new ByteArrayOutputStream()) {
                    byte[] buffer = new byte[16384];
                    long received = 0;
                    String encoding = connection.getContentEncoding();
                    long decodedLength = encoding == null || "identity".equalsIgnoreCase(encoding) ? total : -1;
                    for (int n; (n = input.read(buffer)) > 0; ) {
                        if (out == null) {
                            if (!deliverBody(call, status, decodedLength, buffer, n)) return error("Io", "stream consumer stopped");
                        } else {
                            out.write(buffer, 0, n);
                        }
                        received += n;
                        if (!progress(call, received, total)) return error("Cancelled", "cancelled");
                    }
                    if (out instanceof ByteArrayOutputStream) bytes = ((ByteArrayOutputStream) out).toByteArray();
                }
            }
            String message = connection.getResponseMessage();
            return new Object[] { null, status, message == null ? "" : message, fields.toArray(new String[0]),
                                  bytes == null ? new byte[0] : bytes, connection.getURL().toString() };
        } catch (MalformedURLException e) {
            return error("InvalidUrl", text(e));
        } catch (UnknownHostException e) {
            return error("UnknownHost", text(e));
        } catch (SocketTimeoutException e) {
            return error("Timeout", text(e));
        } catch (SSLException e) {
            return error("Tls", text(e));
        } catch (ConnectException | NoRouteToHostException e) {
            return error("Connect", text(e));
        } catch (SecurityException e) {
            return error("Permission", text(e));
        } catch (IOException e) {
            // NetworkSecurityPolicy: "Cleartext HTTP traffic to <host> not permitted".
            String message = text(e);
            return error(message.contains("Cleartext HTTP traffic") || message.contains("CLEARTEXT communication") ? "Cleartext" : "Io", message);
        } catch (RuntimeException e) {
            return error("Io", text(e));
        } finally {
            sCalls.remove(call);
            if (connection != null) connection.disconnect();
        }
    }

    private static final int QUICK_CONNECT_MS = 500;

    private static boolean bothFamilies(String host) throws UnknownHostException {
        boolean four = false, six = false;
        for (InetAddress address : InetAddress.getAllByName(host)) {
            if (address instanceof Inet6Address) six = true;
            else four = true;
        }
        return four && six;
    }

    /** The request, not connected yet. */
    private static HttpURLConnection open(long call, URL target, String method, String[] headers, byte[] body, String bodyFile,
                                          int connectTimeoutMs, int readTimeoutMs) throws IOException {
        HttpURLConnection connection = (HttpURLConnection) target.openConnection();
        sCalls.put(call, connection);
        connection.setConnectTimeout(connectTimeoutMs);
        connection.setReadTimeout(readTimeoutMs);
        // One exchange: net::Fetch follows redirects (HttpURLConnection does not cross http
        // and https) and retries.
        connection.setInstanceFollowRedirects(false);
        connection.setRequestMethod(method);
        connection.setUseCaches(false);
        for (int i = 0; i + 1 < headers.length; i += 2) connection.addRequestProperty(headers[i], headers[i + 1]);
        if (body != null || bodyFile != null) {
            connection.setDoOutput(true);
            if (body != null) connection.setFixedLengthStreamingMode(body.length);
            else connection.setFixedLengthStreamingMode(new File(bodyFile).length());
        }
        return connection;
    }

    /** Interrupts the call's connection (from any thread). */
    static void cancel(long call) {
        if (KilnHttpEngine.available() && KilnHttpEngine.cancel(call)) return;
        HttpURLConnection connection = sCalls.remove(call);
        if (connection != null) {
            // Closing a socket is network work to StrictMode: not on the caller's (main) thread.
            new Thread(connection::disconnect, "kiln-http-cancel").start();
        }
    }

    private static Object[] error(String kind, String message) { return new Object[] { kind, message }; }

    private static String text(Throwable e) {
        String message = e.getMessage();
        return message == null || message.isEmpty() ? e.getClass().getSimpleName() : message;
    }

    /** The part is in the process (native code): watches the network, from the main thread. */
    static void start() {
        Handler main = new Handler(Looper.getMainLooper());
        KilnApp.whenAttached(() -> {
            if (Looper.myLooper() == main.getLooper()) watch(main);
            else main.post(() -> watch(main));
        });
    }

    private static void watch(Handler main) {
        Context context = KilnApp.context();
        if (context.checkSelfPermission(Manifest.permission.ACCESS_NETWORK_STATE) != PackageManager.PERMISSION_GRANTED) return;
        ConnectivityManager manager = context.getSystemService(ConnectivityManager.class);
        if (manager == null) return;
        Network active = manager.getActiveNetwork();
        NetworkCapabilities now = active == null ? null : manager.getNetworkCapabilities(active);
        report(now);
        manager.registerDefaultNetworkCallback(new ConnectivityManager.NetworkCallback() {
            @Override public void onCapabilitiesChanged(Network network, NetworkCapabilities capabilities) { report(capabilities); }
            @Override public void onLost(Network network) { report(null); }
        }, main);
    }

    private static void report(NetworkCapabilities c) {
        if (c == null) {
            networkChanged(false, false, false, 0);
            return;
        }
        // NetworkState::Transport's order.
        int transport = 0;
        if (c.hasTransport(NetworkCapabilities.TRANSPORT_VPN)) transport = 5;
        else if (c.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)) transport = 1;
        else if (c.hasTransport(NetworkCapabilities.TRANSPORT_CELLULAR)) transport = 2;
        else if (c.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET)) transport = 3;
        else if (c.hasTransport(NetworkCapabilities.TRANSPORT_BLUETOOTH)) transport = 4;
        networkChanged(c.hasCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET),
                       c.hasCapability(NetworkCapabilities.NET_CAPABILITY_VALIDATED),
                       !c.hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_METERED), transport);
    }
}

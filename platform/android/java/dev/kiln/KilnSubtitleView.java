package dev.kiln;

import android.content.Context;
import android.graphics.Color;
import android.os.Handler;
import android.os.Looper;
import android.view.MotionEvent;
import android.webkit.WebSettings;
import android.webkit.WebView;

/** Media3's passive WebView subtitle output. Only locally generated markup is loaded. */
public final class KilnSubtitleView extends WebView {
    private String document;

    public KilnSubtitleView(Context context) {
        super(context);
        setBackgroundColor(Color.TRANSPARENT);
        setFocusable(false);
        setHorizontalScrollBarEnabled(false);
        setVerticalScrollBarEnabled(false);
        setOverScrollMode(OVER_SCROLL_NEVER);
        WebSettings settings = getSettings();
        settings.setJavaScriptEnabled(false);
        settings.setAllowFileAccess(false);
        settings.setAllowContentAccess(false);
        settings.setBlockNetworkLoads(true);
        settings.setTextZoom(100);
    }

    public void showDocument(String html) {
        if (html.equals(document)) return;
        document = html;
        loadDataWithBaseURL(null, html, "text/html", "UTF-8", null);
    }

    public void releaseDocument() {
        stopLoading();
        // The interop holder removes this child immediately after onRelease.
        // WebView.destroy must run after that removal.
        new Handler(Looper.getMainLooper()).post(this::destroy);
    }

    @Override public boolean onTouchEvent(MotionEvent event) { return false; }
    @Override public boolean performClick() { return false; }
}

package cn.crossdesk.mobile;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.os.Handler;
import android.os.Looper;
import android.util.Base64;
import android.widget.ImageView;

import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStreamReader;
import java.net.HttpURLConnection;
import java.net.URL;

public final class BrandingCache {
    private static final String PREFS = "torobyte_branding_cache";
    private static final String ENDPOINT = "https://remoto.torobyte.com/api/account/branding";

    private BrandingCache() {}

    public static void refreshAsync(Context context, Runnable onUpdated) {
        final Context appCtx = context.getApplicationContext();
        new Thread(() -> {
            try {
                HttpURLConnection conn = (HttpURLConnection) new URL(ENDPOINT).openConnection();
                conn.setConnectTimeout(8000);
                conn.setReadTimeout(12000);
                conn.setRequestMethod("GET");
                if (conn.getResponseCode() != 200) return;
                StringBuilder sb = new StringBuilder();
                try (BufferedReader br = new BufferedReader(new InputStreamReader(conn.getInputStream()))) {
                    String line;
                    while ((line = br.readLine()) != null) sb.append(line);
                }
                JSONObject j = new JSONObject(sb.toString());
                SharedPreferences sp = appCtx.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
                SharedPreferences.Editor ed = sp.edit();
                ed.putString("brand_name", j.optString("brand_name", "Torobyte Remoto"));
                ed.putString("primary_color", j.optString("primary_color", "#0284c7"));
                ed.putString("accent_color", j.optString("accent_color", "#0b224b"));
                ed.putLong("updated_at", j.optLong("updated_at", 0));

                File dir = new File(appCtx.getFilesDir(), "branding");
                if (!dir.exists()) dir.mkdirs();
                saveDataUri(j.optString("logo_url", ""), new File(dir, "brand_logo.png"));
                saveDataUri(j.optString("mascot_url", ""), new File(dir, "brand_mascot.png"));
                ed.apply();

                if (onUpdated != null) {
                    new Handler(Looper.getMainLooper()).post(onUpdated);
                }
            } catch (Throwable ignored) {
            }
        }, "torobyte-branding-sync").start();
    }

    private static void saveDataUri(String uri, File target) {
        if (uri == null || !uri.startsWith("data:image/")) {
            if (target.exists()) target.delete();
            return;
        }
        int idx = uri.indexOf(";base64,");
        if (idx < 0) return;
        try {
            byte[] raw = Base64.decode(uri.substring(idx + 8), Base64.DEFAULT);
            if (raw != null && raw.length > 32) {
                try (FileOutputStream fos = new FileOutputStream(target)) {
                    fos.write(raw);
                }
            }
        } catch (Throwable ignored) {
        }
    }

    public static void applyLogo(Context context, ImageView view, int fallbackRes) {
        File f = new File(new File(context.getFilesDir(), "branding"), "brand_logo.png");
        if (f.exists()) {
            Bitmap bmp = BitmapFactory.decodeFile(f.getAbsolutePath());
            if (bmp != null) {
                view.setImageBitmap(bmp);
                return;
            }
        }
        view.setImageResource(fallbackRes);
    }

    public static void applyMascot(Context context, ImageView view, int fallbackRes) {
        File f = new File(new File(context.getFilesDir(), "branding"), "brand_mascot.png");
        if (f.exists()) {
            Bitmap bmp = BitmapFactory.decodeFile(f.getAbsolutePath());
            if (bmp != null) {
                view.setImageBitmap(bmp);
                return;
            }
        }
        view.setImageResource(fallbackRes);
    }
}

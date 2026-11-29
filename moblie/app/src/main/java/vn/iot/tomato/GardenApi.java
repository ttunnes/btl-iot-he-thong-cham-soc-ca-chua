package vn.iot.tomato;

import android.content.ContentResolver;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.net.Uri;
import org.json.JSONObject;
import java.io.*;
import java.net.*;
import java.nio.charset.StandardCharsets;
import java.util.UUID;

final class GardenApi {
    private static HttpURLConnection open(String origin, String path) throws IOException {
        URL base = new URL(origin);
        URL url = new URL(base, path);
        if (!base.getProtocol().equals(url.getProtocol()) || !base.getAuthority().equals(url.getAuthority()))
            throw new IOException("Địa chỉ ảnh nằm ngoài máy chủ đã chọn.");
        HttpURLConnection c = (HttpURLConnection) url.openConnection();
        c.setConnectTimeout(4500);
        c.setReadTimeout(35000);
        c.setInstanceFollowRedirects(false);
        c.setUseCaches(false);
        return c;
    }
    static JSONObject request(String origin, String path, boolean post, ContentResolver resolver, Uri image)
            throws Exception {
        HttpURLConnection c = open(origin, path);
        try {
            if (post) c.setRequestMethod("POST");
            if (image != null) {
                String boundary = UUID.randomUUID().toString();
                c.setDoOutput(true);
                c.setChunkedStreamingMode(16384);
                c.setRequestProperty("Content-Type", "multipart/form-data; boundary=" + boundary);
                String mime = resolver.getType(image);
                if (mime == null || !mime.matches("image/[a-zA-Z0-9.+-]+")) mime = "application/octet-stream";
                try (OutputStream out = c.getOutputStream(); InputStream in = resolver.openInputStream(image)) {
                    if (in == null) throw new IOException("Không mở được ảnh đã chọn.");
                    String header = "--" + boundary + "\r\nContent-Disposition: form-data; name=\"image\"; filename=\"garden-photo\"\r\nContent-Type: " + mime + "\r\n\r\n";
                    out.write(header.getBytes(StandardCharsets.UTF_8));
                    copy(in, out);
                    out.write(("\r\n--" + boundary + "--\r\n").getBytes(StandardCharsets.UTF_8));
                }
            }
            int code = c.getResponseCode();
            boolean ok = code >= 200 && code < 300;
            try (InputStream in = ok ? c.getInputStream() : c.getErrorStream()) {
                ByteArrayOutputStream data = new ByteArrayOutputStream();
                if (in != null) copy(in, data);
                String body = data.toString("UTF-8");
                if (!ok) {
                    String reason = "Máy chủ báo lỗi " + code;
                    try { reason = new JSONObject(body).optString("detail", reason); }
                    catch (org.json.JSONException ignored) { }
                    throw new IOException(reason);
                }
                return new JSONObject(body);
            }
        } finally { c.disconnect(); }
    }
    private static void copy(InputStream in, OutputStream out) throws IOException {
        byte[] buf = new byte[16384];
        int count;
        while ((count = in.read(buf)) != -1) out.write(buf, 0, count);
    }
    static Bitmap image(String origin, String path, int width) throws IOException {
        HttpURLConnection c = open(origin, path);
        try (InputStream in = c.getInputStream()) {
            ByteArrayOutputStream raw = new ByteArrayOutputStream();
            byte[] buf = new byte[16384];
            int count;
            while ((count = in.read(buf)) != -1) {
                if (raw.size() + count > 24000000) throw new IOException("Ảnh quá lớn để hiển thị.");
                raw.write(buf, 0, count);
            }
            byte[] bytes = raw.toByteArray();
            BitmapFactory.Options o = new BitmapFactory.Options();
            o.inJustDecodeBounds = true;
            BitmapFactory.decodeByteArray(bytes, 0, bytes.length, o);
            o.inJustDecodeBounds = false;
            o.inSampleSize = 1;
            while (Math.max(o.outWidth, o.outHeight) / o.inSampleSize > width * 2) o.inSampleSize *= 2;
            return BitmapFactory.decodeByteArray(bytes, 0, bytes.length, o);
        } finally { c.disconnect(); }
    }
}

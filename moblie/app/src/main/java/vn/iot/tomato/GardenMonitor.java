package vn.iot.tomato;

import android.app.*;
import android.content.*;
import android.os.IBinder;
import java.io.*;
import java.net.*;
import java.nio.charset.StandardCharsets;
import org.json.*;

public class GardenMonitor extends Service {
    private static final String SERVICE = "connection", WATER = "water", REPORT = "reports";
    private NotificationManager notifications;
    private Thread worker;
    private volatile boolean running;
    private String previousStatus;

    @Override public void onCreate() {
        super.onCreate();
        notifications = getSystemService(NotificationManager.class);
        channel(SERVICE, "Kết nối với vườn", NotificationManager.IMPORTANCE_LOW);
        channel(WATER, "Cần cấp nước cho bể", NotificationManager.IMPORTANCE_HIGH);
        channel(REPORT, "Báo cáo định kỳ", NotificationManager.IMPORTANCE_DEFAULT);
    }
    private void channel(String id, String name, int importance) {
        notifications.createNotificationChannel(new NotificationChannel(id, name, importance));
    }
    private Notification message(String channel, String title, String body) {
        PendingIntent open = PendingIntent.getActivity(this, 0, new Intent(this, GardenActivity.class),
                PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
        boolean service = SERVICE.equals(channel);
        return new Notification.Builder(this, channel).setSmallIcon(R.drawable.leaf)
                .setContentTitle(title).setContentText(body).setContentIntent(open)
                .setStyle(new Notification.BigTextStyle().bigText(body))
                .setOngoing(service).setOnlyAlertOnce(true).setAutoCancel(!service).build();
    }
    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        if (!running) {
            previousStatus = "Đang kết nối máy chủ";
            startForeground(1, message(SERVICE, "Theo dõi vườn cà chua", previousStatus));
            if (!Config.prefs(this).getBoolean("watch", false)) {
                stopSelf();
                return START_NOT_STICKY;
            }
            running = true;
            worker = new Thread(this::listen, "garden-monitor");
            worker.start();
        }
        return START_STICKY;
    }
    private void status(String body) {
        if (running && !body.equals(previousStatus)) {
            notifications.notify(1, message(SERVICE, "Theo dõi vườn cà chua", body));
            previousStatus = body;
        }
    }
    private JSONObject fetch(String path) throws IOException, JSONException {
        HttpURLConnection c = (HttpURLConnection)new URL(path).openConnection();
        c.setConnectTimeout(5000);
        c.setReadTimeout(7000);
        c.setUseCaches(false);
        c.setInstanceFollowRedirects(false);
        try {
            if (c.getResponseCode() != 200) throw new IOException("HTTP " + c.getResponseCode());
            try (BufferedReader r = new BufferedReader(new InputStreamReader(c.getInputStream(),
                    StandardCharsets.UTF_8))) {
                StringBuilder body = new StringBuilder();
                String line;
                while ((line = r.readLine()) != null) body.append(line);
                return new JSONObject(body.toString());
            }
        } finally { c.disconnect(); }
    }
    private void listen() {
        long retry = 5000;
        while (running && Config.prefs(this).getBoolean("watch", false)) {
            if (!notifications.areNotificationsEnabled()) {
                stopSelf();
                break;
            }
            String origin = Config.server(this);
            long delay;
            try {
                boolean more = poll(origin);
                if (!running) break;
                status("Đang nhận dữ liệu từ " + origin);
                retry = 5000;
                delay = more ? 0 : 10000;
            } catch (IOException | JSONException e) {
                status("Chờ kết nối lại với " + origin);
                delay = retry;
                retry = Math.min(60000, 2 * retry);
            }
            try { if (delay > 0) Thread.sleep(delay); }
            catch (InterruptedException e) { break; }
        }
    }
    private boolean poll(String origin) throws IOException, JSONException {
        SharedPreferences prefs = Config.prefs(this);
        String key = origin + "/";
        String generation = prefs.getString(key + "generation", "");
        String path = origin + "/api/mobile/events";
        if (!generation.isEmpty())
            path += "?after=" + prefs.getLong(key + "cursor", 0) + "&generation="
                    + URLEncoder.encode(generation, "UTF-8");
        JSONObject feed = fetch(path);
        if (!running || !origin.equals(Config.server(this))) return false;
        if (feed.isNull("active_alert_id")) notifications.cancel(origin, 2);
        String nextGeneration = feed.getString("generation");
        boolean first = feed.getBoolean("bootstrap");
        JSONArray events = feed.getJSONArray("items");
        for (int i = 0; i < events.length(); i++) {
            if (!running || !origin.equals(Config.server(this))) return false;
            JSONObject e = events.getJSONObject(i);
            String tag = origin + "/" + nextGeneration + "/" + e.getLong("id");
            String at = e.getString("timestamp");
            int water = e.getInt("water_percent");
            if (e.getInt("water_alert") == 1 && e.getLong("id") == feed.optLong("active_alert_id", -1)) {
                String body = "Mức nước đo lúc " + at + " còn " + water
                        + "%. Hãy kiểm tra và cấp nước cho bể bơm.";
                notifications.notify(origin, 2, message(WATER, "Bể bơm sắp hết nước", body));
            }
            String kind = e.getString("kind");
            if (!first && (kind.equals("report") || kind.equals("synced_report"))) {
                String body = at + " · Độ ẩm đất " + percent(e.optInt("soil_percent", -1))
                        + " · Mức nước " + percent(water);
                String title = kind.equals("report") ? "ESP32 gửi báo cáo định kỳ"
                        : "ESP32 đồng bộ báo cáo đã lưu";
                notifications.notify(tag, 3, message(REPORT, title, body));
            }
        }
        if (running && origin.equals(Config.server(this)) && notifications.areNotificationsEnabled()) {
            if (!prefs.edit().putString(key + "generation", nextGeneration)
                    .putLong(key + "cursor", feed.getLong("cursor")).commit())
                throw new IOException("Không lưu được vị trí báo cáo");
        }
        return feed.getBoolean("has_more");
    }
    private static String percent(int n) { return n >= 0 && n <= 100 ? n + "%" : "chưa đo được"; }
    @Override public void onDestroy() {
        running = false;
        if (worker != null) worker.interrupt();
        stopForeground(STOP_FOREGROUND_REMOVE);
        super.onDestroy();
    }
    @Override public IBinder onBind(Intent intent) { return null; }
}

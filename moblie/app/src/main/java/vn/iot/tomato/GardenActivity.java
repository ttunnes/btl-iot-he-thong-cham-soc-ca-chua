package vn.iot.tomato;

import android.Manifest;
import android.app.*;
import android.content.*;
import android.content.pm.PackageManager;
import android.graphics.*;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.*;
import android.util.LruCache;
import android.view.*;
import android.widget.*;
import org.json.*;
import java.util.Locale;
import java.util.concurrent.*;

public class GardenActivity extends Activity {
    private static final int INK = 0xff192e26, GREEN = 0xff235840, MUTED = 0xff52685c,
            PAPER = 0xfff4f6ef, WHITE = 0xffffffff, LINE = 0xffd6e1d3, CLAY = 0xffa3422e;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final ExecutorService api = Executors.newSingleThreadExecutor();
    private final ExecutorService pictures = Executors.newFixedThreadPool(2);
    private final LruCache<String, Bitmap> cache = new LruCache<String, Bitmap>(8 * 1024 * 1024) {
        @Override protected int sizeOf(String k, Bitmap b) { return b.getByteCount(); }
    };
    private boolean history, visible, busy, loading, reachable;
    private int page = 1, pages = 1, generation;
    private String historyKey = "";
    private JSONObject last;
    private ScrollView scroll;
    private LinearLayout body, rows;
    private TextView connection, time, stage, accuracy, soil, water, distance, pumpState, pageInfo;
    private Button gardenTab, historyTab, check, pump, replace, prev, next;
    private ImageView hero;
    private TextView heroHint;
    private ProgressBar level;
    private final Runnable tick = this::refresh;

    @Override public void onCreate(Bundle saved) {
        super.onCreate(saved);
        if (saved != null) {
            history = saved.getBoolean("history");
            page = saved.getInt("page", 1);
        }
        LinearLayout root = stack();
        root.setBackgroundColor(PAPER);
        root.setOnApplyWindowInsetsListener((v,i) -> {
            v.setPadding(i.getSystemWindowInsetLeft(),i.getSystemWindowInsetTop(),
                    i.getSystemWindowInsetRight(),i.getSystemWindowInsetBottom());
            return i;
        });
        getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR);
        setContentView(root);
        LinearLayout header = row();
        header.setPadding(dp(18),dp(8),dp(12),dp(6));
        root.addView(header);
        header.addView(label("Vườn cà chua",25,INK,true), weight());
        header.addView(button("Cài đặt", false, v -> settings()));
        connection = label("Đang kết nối…",13,MUTED,false);
        connection.setPadding(dp(18),0,dp(16),dp(7));
        root.addView(connection);
        scroll = new ScrollView(this);
        root.addView(scroll, new LinearLayout.LayoutParams(-1,0,1));
        body = stack();
        body.setPadding(dp(14),0,dp(14),dp(16));
        scroll.addView(body);
        LinearLayout nav = row();
        nav.setPadding(dp(12),dp(6),dp(12),dp(6));
        nav.setBackgroundColor(WHITE);
        root.addView(nav);
        gardenTab = button("Tổng quan", false, v -> select(false));
        historyTab = button("Lịch sử", false, v -> select(true));
        nav.addView(gardenTab,weight()); nav.addView(historyTab,weight());
        screen();
    }
    private int dp(int value) { return Math.round(value * getResources().getDisplayMetrics().density); }
    private LinearLayout stack() { LinearLayout l = new LinearLayout(this); l.setOrientation(1); return l; }
    private LinearLayout row() { LinearLayout l = new LinearLayout(this); l.setGravity(Gravity.CENTER_VERTICAL); return l; }
    private LinearLayout.LayoutParams weight() { return new LinearLayout.LayoutParams(0,-2,1); }
    private GradientDrawable shape(int color, int radius) {
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(color); bg.setCornerRadius(dp(radius)); return bg;
    }
    private TextView label(String text,int size,int color,boolean bold) {
        TextView v = new TextView(this); v.setText(text); v.setTextSize(size); v.setTextColor(color);
        if (bold) v.setTypeface(Typeface.DEFAULT,Typeface.BOLD);
        return v;
    }
    private Button button(String s, boolean primary, View.OnClickListener click) {
        Button b = new Button(this); b.setAllCaps(false); b.setTextSize(14); b.setText(s);
        b.setMinHeight(dp(46)); b.setMinimumHeight(dp(46)); b.setMinWidth(0);
        b.setPadding(dp(10),dp(4),dp(10),dp(4)); b.setOnClickListener(click);
        tint(b,primary); return b;
    }
    private void tint(Button b, boolean selected) {
        b.setBackground(shape(selected ? GREEN : PAPER,12));
        b.setTextColor(selected ? WHITE : GREEN);
    }
    private void allow(Button b, boolean enabled) { b.setEnabled(enabled); b.setAlpha(enabled ? 1f : .48f); }
    private LinearLayout card(LinearLayout parent) {
        LinearLayout l = stack(); GradientDrawable bg = shape(WHITE,18); bg.setStroke(dp(1),LINE);
        l.setBackground(bg); l.setPadding(dp(15),dp(13),dp(15),dp(14));
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(-1,-2); p.topMargin=dp(9);
        parent.addView(l,p); return l;
    }
    private TextView line(LinearLayout l,String text,int size,int color,boolean bold) {
        TextView t = label(text,size,color,bold); t.setPadding(0,dp(3),0,dp(3)); l.addView(t); return t;
    }
    private void select(boolean showHistory) {
        if (history == showHistory) return;
        history = showHistory;
        resetRead(); screen(); refresh();
    }
    private void screen() {
        body.removeAllViews(); historyKey = "";
        scroll.scrollTo(0,0);
        tint(gardenTab,!history); tint(historyTab,history);
        if (history) {
            LinearLayout top = row(); body.addView(top);
            top.addView(label("Lịch sử hoạt động",21,INK,true),weight());
            top.addView(button("Làm mới",false,v -> refresh()));
            rows = stack(); body.addView(rows);
            line(rows,"Đang tải lịch sử…",15,MUTED,false);
            LinearLayout pager = row(); body.addView(pager);
            prev = button("Trước",false,v -> changePage(-1)); pager.addView(prev,weight());
            pageInfo = label("Trang " + page,14,INK,true); pager.addView(pageInfo);
            next = button("Sau",false,v -> changePage(1)); pager.addView(next,weight());
            allow(prev,false); allow(next,false);
            return;
        }
        LinearLayout photo = card(body);
        LinearLayout top = row(); photo.addView(top);
        top.addView(label("Ảnh cây",20,INK,true),weight());
        replace = button("Thay ảnh",false,v -> pick()); top.addView(replace);
        FrameLayout frame = new FrameLayout(this); frame.setBackground(shape(PAPER,12));
        frame.setClipToOutline(true); photo.addView(frame,new LinearLayout.LayoutParams(-1,dp(182)));
        hero = new ImageView(this); hero.setScaleType(ImageView.ScaleType.FIT_CENTER);
        hero.setContentDescription("Ảnh cây mới nhất"); frame.addView(hero);
        heroHint = label("Chưa có ảnh",14,MUTED,false); heroHint.setGravity(Gravity.CENTER); frame.addView(heroHint);
        stage = line(photo,"Chờ nhận diện",24,GREEN,true);
        accuracy = line(photo,"",14,MUTED,false);
        time = line(photo,"",12,MUTED,false);
        LinearLayout sensors = card(body);
        line(sensors,"Cảm biến",20,INK,true);
        soil = line(sensors,"Độ ẩm đất   —",17,INK,true);
        water = line(sensors,"Mức nước   —",17,INK,true);
        level = new ProgressBar(this,null,android.R.attr.progressBarStyleHorizontal);
        level.setMax(100); sensors.addView(level,new LinearLayout.LayoutParams(-1,dp(8)));
        distance = line(sensors,"",13,MUTED,false);
        check = button("Kiểm tra ảnh và cảm biến",true,v -> command("/api/control/check",null));
        sensors.addView(check);
        LinearLayout irrigation = card(body); line(irrigation,"Máy bơm",20,INK,true);
        pumpState = line(irrigation,"Chưa có trạng thái",15,MUTED,false);
        pump = button("Bật máy bơm",false,v -> {
            if (last != null) command("/api/control/pump/" + (last.optBoolean("pump_on") ? "off" : "on"),null);
        });
        irrigation.addView(pump);
        if (last != null) render(last);
        controls();
    }
    private void controls() {
        if (history) return;
        boolean canSend = reachable && !busy;
        allow(check,canSend); allow(replace,canSend);
        allow(pump,canSend && last != null && !last.isNull("device_ip"));
    }
    private static String stageName(JSONObject d) {
        switch (d.optString("stage")) {
            case "seedling": return "Cây con";
            case "flowering": return "Ra hoa";
            case "fruiting": return "Ra quả";
            default: return "Chưa xác định";
        }
    }
    private static String action(JSONObject d) {
        switch (d.optString("action")) {
            case "WATER_NOW": return "Tưới tự động";
            case "NO_WATER": return "Không cần tưới";
            case "MANUAL_ON": return "Tưới thủ công";
            case "MANUAL_USER_STOP": return "Đã dừng thủ công";
            case "MANUAL_TARGET_REACHED": case "AUTO_TARGET_REACHED": return "Đã đạt độ ẩm mục tiêu";
            case "MANUAL_MAX_CYCLES_STILL_DRY": case "AUTO_MAX_CYCLES_STILL_DRY": return "Đã tưới 3 nhịp, đất còn khô";
            case "PUMP_STOPPED_LOW_WATER": return "Đã ngắt bơm do mực nước thấp";
            case "PUMP_BLOCKED_LOW_WATER": return "Đã chặn bơm do mực nước thấp";
            case "PERIODIC_CHECK_LOW_WATER": return d.optInt("water_percent",-1)<0 ? "Chưa đo được mực nước" : "Cần châm nước";
            default: return d.optString("action","Chờ dữ liệu");
        }
    }
    private static String percent(int p) { return p < 0 || p > 100 ? "Chưa đo được" : p + "%"; }
    private static String cm(JSONObject d) {
        double n = d.optDouble("water_distance_cm",-1);
        return n >= 0 ? String.format(Locale.getDefault(),"%.1f cm",n) : "Chưa đo được";
    }
    private void render(JSONObject d) {
        boolean measured = !d.optString("timestamp").isEmpty();
        stage.setText(measured ? stageName(d) : "Chờ số đo đầu tiên");
        accuracy.setText(measured ? String.format(Locale.getDefault(),"Độ tin cậy AI %.1f%%  ·  Mục tiêu ẩm %d%%",
                d.optDouble("confidence",0),d.optInt("target_moisture",65)) : "");
        time.setText(d.optString("timestamp"));
        soil.setText("Độ ẩm đất   " + (measured ? percent(d.optInt("soil_percent",-1)) +
                (d.optBoolean("soil_dry") ? "   ·   Đất khô" : "   ·   Đất ẩm") : "—"));
        int p = measured ? d.optInt("water_percent",-1) : -1;
        water.setText("Mức nước   " + (measured ? percent(p) : "—"));
        level.setProgress(Math.max(0,p));
        level.setProgressTintList(android.content.res.ColorStateList.valueOf(p >= 0 && p <= 15 ? CLAY : GREEN));
        distance.setText(measured ? "Khoảng cách tới mặt nước   " + cm(d) : "");
        boolean on = d.optBoolean("pump_on");
        pumpState.setText((on ? "Đang bật" : "Đang tắt") + (measured ? "   ·   " + action(d) : ""));
        pump.setText(on ? "Tắt máy bơm" : "Bật máy bơm");
        String path = d.optString("image_url","");
        if (!path.isEmpty()) showImage(hero,heroHint,path,960);
        else { hero.setTag(null); hero.setImageDrawable(null); heroHint.setText("Chưa có ảnh"); heroHint.setVisibility(View.VISIBLE); }
    }
    private void showImage(ImageView view,TextView hint,String path,int width) {
        String origin = Config.server(this), key = origin + "|" + width + "|" + path;
        if (key.equals(view.getTag())) return;
        view.setTag(key);
        Bitmap saved = cache.get(key);
        view.setImageBitmap(saved);
        if (hint != null) { hint.setText("Đang tải ảnh…"); hint.setVisibility(saved == null ? View.VISIBLE : View.GONE); }
        if (saved != null) return;
        pictures.execute(() -> {
            Bitmap bitmap = null;
            try { bitmap = GardenApi.image(origin,path,width); } catch (Exception ignored) { }
            final Bitmap image = bitmap;
            if (image != null) cache.put(key,image);
            ui.post(() -> {
                if (isDestroyed() || !key.equals(view.getTag())) return;
                view.setImageBitmap(image);
                if (image == null) view.setTag(null);
                if (hint != null) { hint.setText("Chưa tải được ảnh"); hint.setVisibility(image == null ? View.VISIBLE : View.GONE); }
            });
        });
    }
    private void changePage(int delta) {
        int target = page + delta;
        if (target < 1 || target > pages) return;
        page = target; resetRead(); screen(); refresh();
    }
    private void renderHistory(JSONObject d) {
        pages = d.optInt("total_pages",1);
        if (page > pages) { page = pages; resetRead(); refresh(); return; }
        pageInfo.setText("Trang " + page + " / " + pages);
        allow(prev,page > 1); allow(next,page < pages);
        JSONArray list = d.optJSONArray("items");
        if (list == null || list.toString().equals(historyKey)) return;
        historyKey = list.toString(); rows.removeAllViews();
        if (list.length()==0) line(rows,"Chưa có bản ghi.",16,MUTED,false);
        for (int i=0;i<list.length();i++) {
            JSONObject item = list.optJSONObject(i);
            if (item == null) continue;
            LinearLayout c = card(rows), r = row(); c.addView(r);
            String path = item.optString("image_url","");
            if (!path.isEmpty()) {
                ImageView img = new ImageView(this); img.setContentDescription("Ảnh cây");
                img.setScaleType(ImageView.ScaleType.CENTER_CROP);
                LinearLayout.LayoutParams box = new LinearLayout.LayoutParams(dp(68),dp(62)); box.rightMargin=dp(12);
                r.addView(img,box); showImage(img,null,path,156);
            }
            LinearLayout detail = stack(); r.addView(detail,weight());
            line(detail,item.optString("timestamp"),13,MUTED,false);
            line(detail,stageName(item),19,INK,true);
            line(c,"Độ ẩm đất " + percent(item.optInt("soil_percent",-1)) + (item.optBoolean("soil_dry") ? " · Khô" : " · Ẩm"),14,INK,false);
            line(c,"Mức nước " + percent(item.optInt("water_percent",-1)) + "   ·   " + cm(item),14,INK,false);
            line(c,action(item),14,GREEN,true);
        }
    }
    private void resetRead() {
        generation++;
        loading = false;
        ui.removeCallbacks(tick);
    }
    private void refresh() {
        if (!visible || busy || loading) return;
        ui.removeCallbacks(tick);
        loading = true;
        int ticket = generation;
        String server = Config.server(this);
        String path = history ? "/api/history?page=" + page + "&limit=10" : "/api/status";
        api.execute(() -> {
            try {
                JSONObject data = GardenApi.request(server,path,false,null,null);
                ui.post(() -> {
                    if (isDestroyed() || ticket != generation) return;
                    loading = false; reachable = true;
                    if (history) {
                        connection.setText("Đã kết nối máy chủ");
                        renderHistory(data);
                    } else {
                        boolean justStopped = last != null && last.optBoolean("pump_on") && !data.optBoolean("pump_on");
                        last = data;
                        connection.setText(data.isNull("device_ip") ? "Máy chủ đã kết nối · Chờ ESP32" : "Máy chủ đã kết nối · ESP32 đã đăng ký");
                        render(data); controls();
                        if (justStopped) toast(action(data));
                    }
                    schedule();
                });
            } catch (Exception e) {
                ui.post(() -> {
                    if (isDestroyed() || ticket != generation) return;
                    reachable = false; loading = false;
                    connection.setText("Mất kết nối · Kiểm tra Wi-Fi và địa chỉ trong Cài đặt");
                    if (history && historyKey.isEmpty()) {
                        rows.removeAllViews(); line(rows,"Chưa tải được lịch sử.",16,MUTED,false);
                    }
                    controls(); schedule();
                });
            }
        });
    }
    private void schedule() {
        ui.removeCallbacks(tick);
        if (visible) ui.postDelayed(tick,history ? 10000 : 3000);
    }
    private void toast(String message) { Toast.makeText(this,message,Toast.LENGTH_LONG).show(); }
    private void command(String path,Uri image) {
        if (busy || !reachable) return;
        busy = true; resetRead(); controls();
        String server = Config.server(this);
        connection.setText(image != null ? "Đang gửi ảnh để nhận diện…" : "Đang gửi yêu cầu…");
        api.execute(() -> {
            String feedback;
            try {
                JSONObject d = GardenApi.request(server,path,true,getContentResolver(),image);
                if (image != null) feedback = "Đã nhận diện ảnh: " + stageName(d);
                else if (path.endsWith("/on")) feedback = d.optBoolean("single_shot")
                        ? "Đã bật bơm một nhịp 15 giây." : "Đã bật tưới thủ công, tối đa 3 nhịp.";
                else if (path.endsWith("/off")) feedback = "Đã tắt máy bơm.";
                else feedback = "Đã cập nhật ảnh và cảm biến.";
            } catch (Exception e) {
                feedback = e instanceof java.net.SocketTimeoutException ? "Chưa nhận được phản hồi. Hãy kiểm tra lại trạng thái."
                        : "Yêu cầu chưa hoàn tất: " + e.getLocalizedMessage();
            }
            String result = feedback;
            ui.post(() -> {
                if (isDestroyed()) return;
                busy = false; reachable = false; controls();
                if (server.equals(Config.server(this)) && visible) toast(result);
                refresh();
            });
        });
    }
    private void pick() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).setType("image/*").addCategory(Intent.CATEGORY_OPENABLE);
        try { startActivityForResult(i,11); }
        catch (ActivityNotFoundException e) { toast("Điện thoại chưa có trình chọn ảnh."); }
    }
    @Override protected void onActivityResult(int request,int result,Intent data) {
        super.onActivityResult(request,result,data);
        if (request==11 && result==RESULT_OK && data!=null && data.getData()!=null
                && "content".equals(data.getData().getScheme())) command("/api/control/replace-image",data.getData());
    }
    private void settings() {
        LinearLayout panel=stack(); panel.setPadding(dp(22),dp(8),dp(22),dp(4));
        line(panel,"Địa chỉ máy chủ",14,MUTED,true);
        EditText url=new EditText(this); url.setSingleLine(true); url.setText(Config.server(this));
        url.setInputType(android.text.InputType.TYPE_CLASS_TEXT | android.text.InputType.TYPE_TEXT_VARIATION_URI);
        panel.addView(url);
        line(panel,"Thông báo",16,INK,true);
        CheckBox watch=new CheckBox(this);
        watch.setText("Nhận cảnh báo cạn nước và báo cáo ESP32 khi đóng ứng dụng");
        watch.setChecked(watching() && notificationsAllowed()); panel.addView(watch);
        AlertDialog dialog=new AlertDialog.Builder(this).setTitle("Cài đặt vườn").setView(panel)
                .setNegativeButton("Hủy",null).setPositiveButton("Lưu",null).create();
        dialog.setOnShowListener(x -> dialog.getButton(-1).setOnClickListener(v -> {
            String origin;
            try { origin=Config.origin(url.getText().toString()); }
            catch (IllegalArgumentException e) { url.setError("Ví dụ: http://192.168.137.1:3000"); return; }
            if (!origin.equals(Config.server(this))) {
                Config.prefs(this).edit().putString("server",origin).apply();
                reachable=false; last=null; page=1; pages=1; resetRead(); screen();
                connection.setText("Đang kết nối…"); refresh();
            }
            dialog.dismiss();
            if (watch.isChecked()) requestWatch();
            else if (watching()) {
                Config.prefs(this).edit().putBoolean("watch",false).apply();
                stopService(new Intent(this,GardenMonitor.class));
            }
        }));
        dialog.show();
    }
    private boolean watching() { return Config.prefs(this).getBoolean("watch",false); }
    private boolean notificationsAllowed() { return getSystemService(NotificationManager.class).areNotificationsEnabled(); }
    private void requestWatch() {
        if (Build.VERSION.SDK_INT>=33 && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS)!=PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[]{Manifest.permission.POST_NOTIFICATIONS},12);
        } else enableWatch();
    }
    private void enableWatch() {
        if (!notificationsAllowed()) {
            toast("Hãy cho phép thông báo cho Vườn cà chua trong cài đặt Android.");
            startActivity(new Intent(android.provider.Settings.ACTION_APP_NOTIFICATION_SETTINGS)
                    .putExtra(android.provider.Settings.EXTRA_APP_PACKAGE,getPackageName()));
            return;
        }
        Config.prefs(this).edit().putBoolean("watch",true).apply();
        startForegroundService(new Intent(this,GardenMonitor.class));
    }
    @Override public void onRequestPermissionsResult(int request,String[] p,int[] results) {
        super.onRequestPermissionsResult(request,p,results);
        if (request==12 && results.length>0) {
            if (results[0]==PackageManager.PERMISSION_GRANTED) enableWatch();
            else toast("Bạn vẫn có thể xem vườn và điều khiển bơm.");
        }
    }
    @Override protected void onResume() {
        super.onResume(); visible=true; refresh();
        if (watching() && notificationsAllowed()) startForegroundService(new Intent(this,GardenMonitor.class));
    }
    @Override protected void onPause() {
        visible=false; resetRead(); super.onPause();
    }
    @Override protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out); out.putBoolean("history",history); out.putInt("page",page);
    }
    @Override protected void onDestroy() {
        ui.removeCallbacksAndMessages(null); api.shutdownNow(); pictures.shutdownNow();
        super.onDestroy();
    }
}

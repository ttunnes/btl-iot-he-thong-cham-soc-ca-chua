package vn.iot.tomato;

import android.content.Context;
import android.content.SharedPreferences;
import java.net.URI;
import java.util.Locale;

final class Config {
    static final String DEFAULT_URL = "http://192.168.137.1:3000";
    static SharedPreferences prefs(Context c) {
        return c.getSharedPreferences("garden", Context.MODE_PRIVATE);
    }
    static String server(Context c) {
        return prefs(c).getString("server", DEFAULT_URL);
    }
    static String origin(String input) {
        String value = input.trim();
        if (!value.contains("://")) value = "http://" + value;
        URI u = URI.create(value);
        String scheme = u.getScheme().toLowerCase(Locale.ROOT);
        if ((!scheme.equals("http") && !scheme.equals("https")) || u.getHost() == null
                || u.getUserInfo() != null || u.getQuery() != null || u.getFragment() != null
                || !(u.getPath().isEmpty() || u.getPath().equals("/"))
                || u.getPort() == 0 || u.getPort() > 65535)
            throw new IllegalArgumentException();
        return scheme + "://" + u.getRawAuthority().toLowerCase(Locale.ROOT);
    }
}

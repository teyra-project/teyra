"""LocationManager fixtures for a JVM with checked JNI calls."""

TYPES = {
    'android.location.Location': '''
        public class Location {
            private final long time;
            public Location(long value) { time = value; }
            public double getLatitude() {
                if (time == 101) throw new IllegalStateException("expired fix");
                return time == 102 ? Double.NaN : 51.125;
            }
            public double getLongitude() { return -2.25; }
            public float getAccuracy() { return 12.5f; }
            public double getAltitude() { return 31.75; }
            public long getTime() { return time; }
        }''',

    'android.location.LocationManager': '''
        import java.util.List;
        public class LocationManager {
            public int mode;
            public List<String> getAllProviders() {
                if (mode == 1) return List.of("network");
                return List.of("fused", "network", "gps");
            }
            public Location getLastKnownLocation(String provider) {
                if (!getAllProviders().contains(provider)) throw new IllegalArgumentException(provider);
                if (mode == 2) return null;
                if (mode == 3) throw new SecurityException("permission revoked");
                if (mode == 4) return new Location(101);
                if (mode == 5) return new Location(102);
                if (mode == 6) return new Location(0);
                if (mode == 7 && provider.equals("fused")) return null;
                return new Location(switch (provider) {
                    case "gps" -> 1700000000010L;
                    case "network" -> 1700000000020L;
                    default -> 1700000000001L;
                });
            }
        }'''
}

CONTEXT = '''
    private final android.location.LocationManager locations = new android.location.LocationManager();
    private boolean coarse = true;
    private int locationRequestCode;
    public void locationMode(int mode) { locations.mode = mode; }
    public void grantCoarse(boolean granted) { coarse = granted; }
    public int checkSelfPermission(String name) {
        return coarse && name.equals("android.permission.ACCESS_COARSE_LOCATION") ? 0 : -1;
    }
    public void requestPermissions(String[] names, int requestId) {
        if (names.length != 2 || !java.util.Set.of(names).equals(java.util.Set.of(
                "android.permission.ACCESS_COARSE_LOCATION",
                "android.permission.ACCESS_FINE_LOCATION"))) {
            throw new IllegalArgumentException("expected a joint location prompt");
        }
        locationRequestCode = requestId;
    }
    public int locationRequestCode() { return locationRequestCode; }
'''

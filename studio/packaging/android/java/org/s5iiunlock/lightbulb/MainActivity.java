package org.s5iiunlock.lightbulb;

import android.app.PendingIntent;
import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.database.Cursor;
import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbDeviceConnection;
import android.hardware.usb.UsbManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.ParcelFileDescriptor;
import android.os.storage.StorageManager;
import android.os.storage.StorageVolume;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import android.system.Os;
import android.system.StructStatVfs;
import java.io.ByteArrayOutputStream;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.util.ArrayList;
import org.libsdl.app.SDLActivity;

/** SDL's activity plus the Android-only parts: USB permission and SD card documents. */
public class MainActivity extends SDLActivity {
    private static final int PICK_CARD = 0x4C42;
    private static MainActivity self;

    private static native void nativeInit();
    private static native void nativeCardPicked(String treeUri);

    @Override protected String[] getLibraries() { return new String[] {"SDL3", "main"}; }

    @Override protected void onCreate(Bundle b) {
        self = this;
        super.onCreate(b);
        fastestDisplayMode();
        if (!mBrokenLibraries) nativeInit();
    }

    /** Android may otherwise keep the app at 60 Hz on a 120 Hz screen. */
    private void fastestDisplayMode() {
        android.view.Display d = getWindowManager().getDefaultDisplay();
        android.view.Display.Mode best = d.getMode();
        for (android.view.Display.Mode m : d.getSupportedModes())
            if (m.getPhysicalWidth() == best.getPhysicalWidth() && m.getPhysicalHeight() == best.getPhysicalHeight()
                    && m.getRefreshRate() > best.getRefreshRate()) best = m;
        android.view.WindowManager.LayoutParams p = getWindow().getAttributes();
        p.preferredDisplayModeId = best.getModeId();
        getWindow().setAttributes(p);
    }

    @Override protected void onDestroy() {
        super.onDestroy();
        System.exit(0);  // native state must not survive into the next start
    }

    // -------------------------------------------------------------- updates
    /** "" when done, otherwise what went wrong. */
    public static String download(String url, String file, long max) {
        if (!url.startsWith("https://")) return "Not a secure address.";
        java.net.HttpURLConnection c = null;
        try {
            c = (java.net.HttpURLConnection) new java.net.URL(url).openConnection();  // follows https redirects only
            c.setConnectTimeout(10000);
            c.setReadTimeout(15000);
            c.setRequestProperty("User-Agent", "lightbulb-studio");
            int code = c.getResponseCode();
            if (code == 404) return "Nothing to download there yet.";
            if (code != 200) return "GitHub answered with error " + code + ".";
            try (java.io.InputStream in = c.getInputStream(); FileOutputStream out = new FileOutputStream(file)) {
                byte[] buf = new byte[65536];
                long total = 0;
                int n;
                while ((n = in.read(buf)) > 0) {
                    if ((total += n) > max) return "The download has the wrong size.";
                    out.write(buf, 0, n);
                }
            }
            return "";
        } catch (Exception e) {
            return "No connection to GitHub.";
        } finally {
            if (c != null) c.disconnect();
        }
    }

    private static android.content.BroadcastReceiver installResult;

    /** Hands the file to Android, which asks the user. It must be signed with the same key as this app. */
    public static String installApk(String file) {
        try {
            android.content.pm.PackageInstaller pi = self.getPackageManager().getPackageInstaller();
            android.content.pm.PackageInstaller.SessionParams p = new android.content.pm.PackageInstaller.SessionParams(
                    android.content.pm.PackageInstaller.SessionParams.MODE_FULL_INSTALL);
            p.setAppPackageName(self.getPackageName());
            String action = self.getPackageName() + ".INSTALL";
            if (installResult == null) {
                installResult = new android.content.BroadcastReceiver() {
                    @Override public void onReceive(Context ctx, Intent i) {
                        int s = i.getIntExtra(android.content.pm.PackageInstaller.EXTRA_STATUS, -1);
                        if (s == android.content.pm.PackageInstaller.STATUS_PENDING_USER_ACTION) {
                            Intent ask = (Intent) i.getParcelableExtra(Intent.EXTRA_INTENT);
                            if (ask != null) self.startActivity(ask);
                        } else if (s != android.content.pm.PackageInstaller.STATUS_SUCCESS
                                && s != android.content.pm.PackageInstaller.STATUS_FAILURE_ABORTED) {
                            String m = i.getStringExtra(android.content.pm.PackageInstaller.EXTRA_STATUS_MESSAGE);
                            android.widget.Toast.makeText(self, "Update not installed: " + m, android.widget.Toast.LENGTH_LONG).show();
                        }
                    }
                };
                android.content.IntentFilter f = new android.content.IntentFilter(action);
                if (Build.VERSION.SDK_INT >= 33) self.registerReceiver(installResult, f, Context.RECEIVER_NOT_EXPORTED);
                else self.registerReceiver(installResult, f);
            }
            int id = pi.createSession(p);
            try (android.content.pm.PackageInstaller.Session s = pi.openSession(id)) {
                try (FileInputStream in = new FileInputStream(file);
                     java.io.OutputStream out = s.openWrite("app", 0, new java.io.File(file).length())) {
                    byte[] buf = new byte[65536];
                    int n;
                    while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
                    s.fsync(out);
                }
                Intent i = new Intent(action).setPackage(self.getPackageName());
                int flags = Build.VERSION.SDK_INT >= 31 ? PendingIntent.FLAG_MUTABLE | PendingIntent.FLAG_UPDATE_CURRENT
                                                        : PendingIntent.FLAG_UPDATE_CURRENT;
                s.commit(PendingIntent.getBroadcast(self, id, i, flags).getIntentSender());
            }
            return "";
        } catch (Exception e) {
            return "Android could not start the installation: " + e.getMessage();
        }
    }

    // ------------------------------------------------------------------ USB
    private static UsbDeviceConnection conn;
    private static String askedFor = "";

    /** File descriptor, or -1 not plugged in, -2 waiting for permission, -3 could not open. */
    public static synchronized int usbOpen() {
        UsbManager m = (UsbManager) self.getSystemService(Context.USB_SERVICE);
        if (m == null) return -1;
        UsbDevice cam = null;
        for (UsbDevice d : m.getDeviceList().values())
            if (d.getVendorId() == 0x04DA && d.getProductId() == 0x2370) cam = d;
        if (cam == null) { askedFor = ""; return -1; }
        if (!m.hasPermission(cam)) {
            if (!askedFor.equals(cam.getDeviceName())) {
                askedFor = cam.getDeviceName();
                Intent i = new Intent("org.s5iiunlock.lightbulb.USB").setPackage(self.getPackageName());
                m.requestPermission(cam, PendingIntent.getBroadcast(self, 0, i, PendingIntent.FLAG_MUTABLE));
            }
            return -2;
        }
        usbClose();
        conn = m.openDevice(cam);
        return conn == null ? -3 : conn.getFileDescriptor();
    }

    public static synchronized void usbClose() {
        if (conn != null) conn.close();
        conn = null;
    }

    public static synchronized void usbAskAgain() { askedFor = ""; }

    // -------------------------------------------------------------- SD card
    public static void pickCard() {
        self.runOnUiThread(() -> {
            Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
            i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION
                    | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
            try { self.startActivityForResult(i, PICK_CARD); } catch (Exception e) { /* no file manager */ }
        });
    }

    @Override protected void onActivityResult(int code, int result, Intent data) {
        if (code == PICK_CARD) {
            if (result == RESULT_OK && data != null && data.getData() != null) {
                Uri u = data.getData();
                try {
                    getContentResolver().takePersistableUriPermission(
                            u, Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
                } catch (SecurityException e) {
                    try {
                        getContentResolver().takePersistableUriPermission(u, Intent.FLAG_GRANT_READ_URI_PERMISSION);
                    } catch (SecurityException ignored) { /* works until the app closes */ }
                }
                nativeCardPicked(u.toString());
            }
            return;
        }
        super.onActivityResult(code, result, data);
    }

    /** 0 not needed on this Android version, 1 allowed, 2 not allowed yet */
    public static int allFiles() {
        if (Build.VERSION.SDK_INT < 30) return 0;
        return Environment.isExternalStorageManager() ? 1 : 2;
    }

    public static void askAllFiles() {
        if (Build.VERSION.SDK_INT < 30) return;
        self.runOnUiThread(() -> {
            try {
                self.startActivity(new Intent(android.provider.Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                        Uri.parse("package:" + self.getPackageName())));
            } catch (Exception e) {
                self.startActivity(new Intent(android.provider.Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
            }
        });
    }

    private static String toHex(String s) {
        byte[] b = s.getBytes(java.nio.charset.StandardCharsets.UTF_8);
        StringBuilder sb = new StringBuilder(b.length * 2);
        final char[] d = "0123456789abcdef".toCharArray();
        for (byte x : b) { sb.append(d[(x >> 4) & 0xF]); sb.append(d[x & 0xF]); }
        return sb.toString();
    }

    /** path \t name \t read-only (0/1) for every removable card (POSIX + persisted SAF trees) */
    public static String[] volumes() {
        ArrayList<String> out = new ArrayList<>();
        java.util.HashSet<String> seen = new java.util.HashSet<>();
        if (allFiles() == 1) {
            StorageManager sm = (StorageManager) self.getSystemService(Context.STORAGE_SERVICE);
            if (sm != null) {
                for (StorageVolume v : sm.getStorageVolumes()) {
                    if (v.isPrimary() || !v.isRemovable()) continue;
                    java.io.File dir = (Build.VERSION.SDK_INT >= 30) ? v.getDirectory() : null;
                    if (dir == null && v.getUuid() != null) {
                        java.io.File cand = new java.io.File("/storage/" + v.getUuid());
                        if (cand.isDirectory() && cand.canRead()) dir = cand;
                    }
                    if (dir == null) continue;
                    boolean ro = Environment.MEDIA_MOUNTED_READ_ONLY.equals(v.getState());
                    if (!ro && !Environment.MEDIA_MOUNTED.equals(v.getState())) continue;
                    String p = dir.getPath();
                    if (seen.add(p)) out.add(p + "\t" + v.getDescription(self) + "\t" + (ro ? 1 : 0));
                }
            }
            // Fallback scan of /storage/* for USB-C OTG readers omitted by StorageVolume.getDirectory()
            java.io.File storage = new java.io.File("/storage");
            java.io.File[] kids = storage.listFiles();
            if (kids != null) {
                for (java.io.File f : kids) {
                    String n = f.getName();
                    if (n.equals("emulated") || n.equals("self") || !f.isDirectory() || !f.canRead()) continue;
                    String p = f.getPath();
                    if (seen.add(p)) out.add(p + "\tSD card (" + n + ")\t" + (f.canWrite() ? 0 : 1));
                }
            }
        }
        // Always include persisted SAF tree permissions so picked cards stay recognized automatically
        try {
            for (android.content.UriPermission perm : cr().getPersistedUriPermissions()) {
                if (!perm.isReadPermission()) continue;
                Uri u = perm.getUri();
                if (u == null || !DocumentsContract.isTreeUri(u)) continue;
                String t = u.toString();
                if (cardStat(t, "")[0] != 2) continue;
                String safPath = "/saf/" + toHex(t);
                if (seen.add(safPath)) {
                    out.add(safPath + "\t" + cardLabel(t) + "\t" + (perm.isWritePermission() ? 0 : 1));
                }
            }
        } catch (Exception ignored) {}
        return out.toArray(new String[0]);
    }

    public static void openStorageSettings() {
        self.runOnUiThread(() -> {
            try { self.startActivity(new Intent(android.provider.Settings.ACTION_INTERNAL_STORAGE_SETTINGS)); }
            catch (Exception e) { self.startActivity(new Intent(android.provider.Settings.ACTION_SETTINGS)); }
        });
    }

    private static ContentResolver cr() { return self.getContentResolver(); }

    private static String rootId(Uri tree) { return DocumentsContract.getTreeDocumentId(tree); }

    /** Document id of tree + relative path, or null. Looks names up step by step (any provider). */
    private static String find(Uri tree, String rel) {
        String id = rootId(tree);
        for (String part : rel.split("/")) {
            if (part.isEmpty()) continue;
            id = child(tree, id, part);
            if (id == null) return null;
        }
        return id;
    }

    private static String child(Uri tree, String parent, String name) {
        Uri kids = DocumentsContract.buildChildDocumentsUriUsingTree(tree, parent);
        try (Cursor c = cr().query(kids, new String[] {Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME}, null, null, null)) {
            while (c != null && c.moveToNext())
                if (name.equalsIgnoreCase(c.getString(1))) return c.getString(0);
        }
        return null;
    }

    private static Uri doc(Uri tree, String id) { return DocumentsContract.buildDocumentUriUsingTree(tree, id); }

    /** {kind (0 none, 1 file, 2 folder), size, time} */
    public static long[] cardStat(String t, String rel) {
        try {
            Uri tree = Uri.parse(t);
            String id = find(tree, rel);
            if (id == null) return new long[] {0, 0, 0};
            boolean isRoot = (rel == null || rel.isEmpty());
            try (Cursor c = cr().query(doc(tree, id),
                    new String[] {Document.COLUMN_MIME_TYPE, Document.COLUMN_SIZE, Document.COLUMN_LAST_MODIFIED}, null, null, null)) {
                if (c != null && c.moveToFirst()) {
                    String mime = c.isNull(0) ? "" : c.getString(0);
                    long sz = c.isNull(1) ? 0L : c.getLong(1);
                    long mt = c.isNull(2) ? 0L : c.getLong(2);
                    boolean isDir = Document.MIME_TYPE_DIR.equals(mime) || isRoot;
                    return new long[] {isDir ? 2 : 1, sz, mt};
                }
            } catch (Exception ignored) {}
            // Many Android 13-15 ExternalStorageProvider roots refuse doc(tree, rootId) queries
            // or omit MIME_TYPE_DIR; verify the tree root is readable by opening its child cursor!
            if (isRoot) {
                Uri kids = DocumentsContract.buildChildDocumentsUriUsingTree(tree, id);
                try (Cursor c = cr().query(kids, new String[] {Document.COLUMN_DOCUMENT_ID}, null, null, null)) {
                    if (c != null) return new long[] {2, 0, 0};
                }
            }
            return new long[] {0, 0, 0};
        } catch (Exception e) { return new long[] {0, 0, 0}; }
    }

    public static byte[] cardRead(String t, String rel, long max) {
        try {
            Uri tree = Uri.parse(t);
            String id = find(tree, rel);
            if (id == null) return null;
            try (ParcelFileDescriptor fd = cr().openFileDescriptor(doc(tree, id), "r");
                 FileInputStream in = new FileInputStream(fd.getFileDescriptor())) {
                ByteArrayOutputStream out = new ByteArrayOutputStream();
                byte[] buf = new byte[65536];
                int n;
                while (out.size() < max && (n = in.read(buf, 0, (int) Math.min(buf.length, max - out.size()))) > 0) out.write(buf, 0, n);
                return out.toByteArray();
            }
        } catch (Exception e) { return null; }
    }

    /** A read-only file descriptor the caller owns (RAW clips are read in place), or -1. */
    public static int cardOpenFd(String t, String rel) {
        try {
            Uri tree = Uri.parse(t);
            String id = find(tree, rel);
            if (id == null) return -1;
            ParcelFileDescriptor fd = cr().openFileDescriptor(doc(tree, id), "r");
            return fd == null ? -1 : fd.detachFd();
        } catch (Exception e) { return -1; }
    }

    /** "" when done, otherwise what went wrong. */
    public static String cardWrite(String t, String rel, byte[] data) {
        try {
            Uri tree = Uri.parse(t);
            int slash = rel.lastIndexOf('/');
            String name = rel.substring(slash + 1), dir = rootId(tree);
            for (String part : (slash < 0 ? "" : rel.substring(0, slash)).split("/")) {
                if (part.isEmpty()) continue;
                String next = child(tree, dir, part);
                if (next == null) {
                    Uri made = DocumentsContract.createDocument(cr(), doc(tree, dir), Document.MIME_TYPE_DIR, part);
                    if (made == null) return "could not create the folder " + part;
                    next = DocumentsContract.getDocumentId(made);
                }
                dir = next;
            }
            String id = child(tree, dir, name);
            if (id == null) {
                String mime = name.toUpperCase().endsWith(".TXT") ? "text/plain" : "application/octet-stream";
                Uri made = DocumentsContract.createDocument(cr(), doc(tree, dir), mime, name);
                if (made == null) return "could not create " + name;
                id = DocumentsContract.getDocumentId(made);
                String real = nameOf(tree, id);
                if (!name.equalsIgnoreCase(real)) {
                    DocumentsContract.deleteDocument(cr(), doc(tree, id));
                    return "the system named the file " + real + " instead of " + name;
                }
            }
            try (ParcelFileDescriptor fd = cr().openFileDescriptor(doc(tree, id), "rwt");
                 FileOutputStream out = new FileOutputStream(fd.getFileDescriptor())) {
                out.write(data);
                out.flush();
                fd.getFileDescriptor().sync();
            }
            return "";
        } catch (Exception e) { return String.valueOf(e.getMessage()); }
    }

    private static String nameOf(Uri tree, String id) {
        try (Cursor c = cr().query(doc(tree, id), new String[] {Document.COLUMN_DISPLAY_NAME}, null, null, null)) {
            return c != null && c.moveToFirst() ? c.getString(0) : "";
        }
    }

    public static String cardRemove(String t, String rel) {
        try {
            Uri tree = Uri.parse(t);
            String id = find(tree, rel);
            if (id == null) return "not found";
            return DocumentsContract.deleteDocument(cr(), doc(tree, id)) ? "" : "could not delete";
        } catch (Exception e) { return String.valueOf(e.getMessage()); }
    }

    public static String cardRename(String t, String rel, String name) {
        try {
            Uri tree = Uri.parse(t);
            String id = find(tree, rel);
            if (id == null) return "not found";
            return DocumentsContract.renameDocument(cr(), doc(tree, id), name) != null ? "" : "could not rename";
        } catch (Exception e) { return String.valueOf(e.getMessage()); }
    }

    /** name \t kind \t size \t time per entry */
    public static String[] cardList(String t, String rel) {
        ArrayList<String> out = new ArrayList<>();
        try {
            Uri tree = Uri.parse(t);
            String id = find(tree, rel);
            if (id == null) return new String[0];
            try (Cursor c = cr().query(DocumentsContract.buildChildDocumentsUriUsingTree(tree, id),
                    new String[] {Document.COLUMN_DISPLAY_NAME, Document.COLUMN_MIME_TYPE, Document.COLUMN_SIZE, Document.COLUMN_LAST_MODIFIED},
                    null, null, null)) {
                while (c != null && c.moveToNext())
                    out.add(c.getString(0) + "\t" + (Document.MIME_TYPE_DIR.equals(c.getString(1)) ? 2 : 1) + "\t" + c.getLong(2) + "\t" + c.getLong(3));
            }
        } catch (Exception e) { /* card gone */ }
        return out.toArray(new String[0]);
    }

    /** {free, total}, or null when the provider does not say. */
    public static long[] cardSpace(String t) {
        try {
            Uri tree = Uri.parse(t);
            try (ParcelFileDescriptor fd = cr().openFileDescriptor(doc(tree, rootId(tree)), "r")) {
                StructStatVfs s = Os.fstatvfs(fd.getFileDescriptor());
                return new long[] {s.f_bavail * s.f_frsize, s.f_blocks * s.f_frsize};
            }
        } catch (Exception e) { return null; }
    }

    public static String cardLabel(String t) {
        try {
            Uri tree = Uri.parse(t);
            String rid = rootId(tree);
            String n = nameOf(tree, rid);
            if (n != null && !n.isEmpty() && !n.equalsIgnoreCase("primary")) return n;
            if (rid != null && !rid.isEmpty()) {
                String clean = rid.endsWith(":") ? rid.substring(0, rid.length() - 1) : rid;
                if (!clean.isEmpty()) return "SD card (" + clean + ")";
            }
            return "SD card";
        } catch (Exception e) { return "SD card"; }
    }
}

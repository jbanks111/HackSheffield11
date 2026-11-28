package org.libsdl.app;

// UsbLink: connects two phones over one USB-C cable using Android Open Accessory (AOA).
//
// No buttons needed. Every 0.5 s while disconnected it checks:
//   - Is there a USB accessory?  -> this phone is the GUEST, open it.
//   - Is there a USB device?     -> this phone is the HOST, switch it to accessory mode, then open it.
// Bytes received go to C++ (nativeOnBytes). C++ sends bytes by calling UsbLink.send().

import android.app.Activity;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.hardware.usb.UsbAccessory;
import android.hardware.usb.UsbConstants;
import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbDeviceConnection;
import android.hardware.usb.UsbEndpoint;
import android.hardware.usb.UsbInterface;
import android.hardware.usb.UsbManager;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.util.Log;

import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

public class UsbLink {
    private static final String TAG = "USBLINK";
    private static final String ACTION_USB_PERMISSION = "org.libsdl.app.USB_PERMISSION";
    // Must match android/res/xml/accessory_filter.xml exactly
    private static final String MANUFACTURER = "HackSheffield";
    private static final String MODEL = "GungeonLink";
    private static final String VERSION = "1.0";

    // ---- Implemented in C++ (starter/src/usb_link.cpp) ----
    static native void nativeOnConnected(boolean isHost);
    static native void nativeOnBytes(byte[] data, int length);
    static native void nativeOnDisconnected();
    static native void nativeOnStatus(String status);

    private interface Reader { int read(byte[] buf) throws IOException; }
    private interface Writer { void write(byte[] data) throws IOException; }

    private static Activity activity;
    private static UsbManager usb;
    private static final Handler main = new Handler(Looper.getMainLooper());
    private static final LinkedBlockingQueue<byte[]> writeQueue = new LinkedBlockingQueue<>();

    private static volatile boolean connected = false;
    private static boolean started = false;
    private static boolean permissionPending = false;
    private static boolean deniedUntilReplug = false;
    private static String switchedDevice = null; // device we already sent START to
    private static UsbDeviceConnection hostConn;
    private static ParcelFileDescriptor accessoryPfd;
    private static String lastStatus = "";

    // ------------------------------------------------------------ lifecycle

    public static void start(Activity a) {
        if (started) return;
        started = true;
        activity = a;
        usb = (UsbManager) a.getSystemService(Context.USB_SERVICE);

        IntentFilter f = new IntentFilter();
        f.addAction(ACTION_USB_PERMISSION);
        f.addAction(UsbManager.ACTION_USB_DEVICE_DETACHED);
        f.addAction(UsbManager.ACTION_USB_ACCESSORY_DETACHED);
        if (Build.VERSION.SDK_INT >= 33) {
            a.registerReceiver(receiver, f, Context.RECEIVER_NOT_EXPORTED);
        } else {
            a.registerReceiver(receiver, f);
        }
        main.post(poll);
    }

    public static void stop() {
        if (!started) return;
        started = false;
        main.removeCallbacks(poll);
        disconnect("app closing");
        try { activity.unregisterReceiver(receiver); } catch (Exception ignored) {}
    }

    // Called from C++ on the game thread. Never blocks.
    public static void send(byte[] data) {
        if (!connected) return;
        // If the cable can't keep up, drop the oldest messages rather than falling further and
        // further behind (each queued item is a whole message, so dropping one is safe).
        while (writeQueue.size() > 120) writeQueue.poll();
        writeQueue.offer(data);
    }

    // ------------------------------------------------------------ polling

    private static final Runnable poll = new Runnable() {
        @Override public void run() {
            if (!started) return;
            if (!connected) {
                try { tryConnect(); } catch (Exception e) { status("USB error: " + e.getMessage()); }
            }
            main.postDelayed(this, 500);
        }
    };

    private static void tryConnect() {
        if (permissionPending) return;
        if (deniedUntilReplug) { status("USB: permission denied - unplug and replug"); return; }

        // Guest side: the other phone has switched us into accessory mode.
        UsbAccessory[] accessories = usb.getAccessoryList();
        if (accessories != null && accessories.length > 0) {
            UsbAccessory acc = accessories[0];
            if (!usb.hasPermission(acc)) {
                status("USB guest: asking permission");
                permissionPending = true;
                usb.requestPermission(acc, permissionIntent());
                return;
            }
            openAccessory(acc);
            return;
        }

        // Host side: we can see the other phone as a USB device.
        for (UsbDevice dev : usb.getDeviceList().values()) {
            if (!usb.hasPermission(dev)) {
                status("USB host: asking permission");
                permissionPending = true;
                usb.requestPermission(dev, permissionIntent());
                return;
            }
            if (isAccessoryMode(dev)) {
                openHost(dev);
            } else if (!dev.getDeviceName().equals(switchedDevice)) {
                switchedDevice = dev.getDeviceName();
                switchToAccessory(dev);
            }
            return;
        }

        status("USB: waiting for cable");
    }

    private static PendingIntent permissionIntent() {
        Intent i = new Intent(ACTION_USB_PERMISSION).setPackage(activity.getPackageName());
        int flags = Build.VERSION.SDK_INT >= 31 ? PendingIntent.FLAG_MUTABLE : 0;
        return PendingIntent.getBroadcast(activity, 0, i, flags);
    }

    private static final BroadcastReceiver receiver = new BroadcastReceiver() {
        @Override public void onReceive(Context c, Intent intent) {
            String action = intent.getAction();
            if (ACTION_USB_PERMISSION.equals(action)) {
                permissionPending = false;
                boolean granted = intent.getBooleanExtra(UsbManager.EXTRA_PERMISSION_GRANTED, false);
                if (!granted) deniedUntilReplug = true;
                status(granted ? "USB: permission granted" : "USB: permission denied");
            } else if (UsbManager.ACTION_USB_DEVICE_DETACHED.equals(action)
                    || UsbManager.ACTION_USB_ACCESSORY_DETACHED.equals(action)) {
                switchedDevice = null;
                deniedUntilReplug = false;
                if (connected) disconnect("cable unplugged");
            }
        }
    };

    // ------------------------------------------------------------ host

    private static boolean isAccessoryMode(UsbDevice d) {
        return d.getVendorId() == 0x18D1 && d.getProductId() >= 0x2D00 && d.getProductId() <= 0x2D05;
    }

    private static void switchToAccessory(UsbDevice dev) {
        UsbDeviceConnection conn = usb.openDevice(dev);
        if (conn == null) { status("USB host: openDevice failed"); return; }
        try {
            byte[] buf = new byte[2];
            // 51 = GET_PROTOCOL; 0xC0 = USB_DIR_IN | USB_TYPE_VENDOR
            int r = conn.controlTransfer(0xC0, 51, 0, 0, buf, 2, 1000);
            if (r < 2) { status("USB host: other phone does not support AOA"); return; }
            int version = (buf[0] & 0xFF) | ((buf[1] & 0xFF) << 8);
            if (version < 1) { status("USB host: AOA version 0"); return; }

            sendString(conn, 0, MANUFACTURER);
            sendString(conn, 1, MODEL);
            sendString(conn, 2, "Gungeon 2P link");
            sendString(conn, 3, VERSION);
            sendString(conn, 4, "https://example.com");
            sendString(conn, 5, "0001");
            conn.controlTransfer(0x40, 53, 0, 0, null, 0, 1000); // 53 = START
            status("USB host: switching other phone to accessory mode...");
        } finally {
            conn.close();
        }
    }

    private static void sendString(UsbDeviceConnection conn, int index, String s) {
        byte[] b = (s + "\u0000").getBytes();
        // 52 = SEND_STRING; 0x40 = USB_DIR_OUT | USB_TYPE_VENDOR
        conn.controlTransfer(0x40, 52, 0, index, b, b.length, 1000);
    }

    private static void openHost(UsbDevice dev) {
        UsbInterface intf = dev.getInterface(0);
        UsbEndpoint in = null, out = null;
        for (int i = 0; i < intf.getEndpointCount(); i++) {
            UsbEndpoint ep = intf.getEndpoint(i);
            if (ep.getType() == UsbConstants.USB_ENDPOINT_XFER_BULK) {
                if (ep.getDirection() == UsbConstants.USB_DIR_IN) in = ep; else out = ep;
            }
        }
        if (in == null || out == null) { status("USB host: no bulk endpoints"); return; }
        final UsbDeviceConnection conn = usb.openDevice(dev);
        if (conn == null) { status("USB host: openDevice failed"); return; }
        if (!conn.claimInterface(intf, true)) { conn.close(); status("USB host: claimInterface failed"); return; }
        hostConn = conn;
        final UsbEndpoint inEp = in, outEp = out;
        startThreads(
            buf -> conn.bulkTransfer(inEp, buf, buf.length, 0),
            data -> { if (conn.bulkTransfer(outEp, data, data.length, 1000) < 0) throw new IOException("bulkTransfer failed"); },
            true);
    }

    // ------------------------------------------------------------ guest

    private static void openAccessory(UsbAccessory acc) {
        ParcelFileDescriptor pfd = usb.openAccessory(acc);
        if (pfd == null) { status("USB guest: openAccessory failed"); return; }
        accessoryPfd = pfd;
        final FileInputStream input = new FileInputStream(pfd.getFileDescriptor());
        final FileOutputStream output = new FileOutputStream(pfd.getFileDescriptor());
        startThreads(input::read, output::write, false);
    }

    // ------------------------------------------------------------ shared

    private static void startThreads(final Reader reader, final Writer writer, boolean isHost) {
        writeQueue.clear();
        connected = true;
        nativeOnConnected(isHost);
        status(isHost ? "USB: connected (host)" : "USB: connected (guest)");

        new Thread(() -> {
            byte[] buf = new byte[16384]; // keep at 16 KB: smaller reads fail on some phones
            try {
                while (connected) {
                    int n = reader.read(buf);
                    if (n < 0) break;
                    if (n > 0) nativeOnBytes(buf, n);
                }
            } catch (Exception e) {
                Log.w(TAG, "read: " + e);
            }
            main.post(() -> disconnect("connection lost"));
        }, "usb-read").start();

        new Thread(() -> {
            try {
                while (connected) {
                    byte[] data = writeQueue.poll(200, TimeUnit.MILLISECONDS);
                    if (data != null) writer.write(data);
                }
            } catch (Exception e) {
                Log.w(TAG, "write: " + e);
                main.post(() -> disconnect("write failed"));
            }
        }, "usb-write").start();
    }

    private static void disconnect(String reason) {
        if (!connected && hostConn == null && accessoryPfd == null) return;
        connected = false;
        try { if (hostConn != null) hostConn.close(); } catch (Exception ignored) {}
        try { if (accessoryPfd != null) accessoryPfd.close(); } catch (Exception ignored) {}
        hostConn = null;
        accessoryPfd = null;
        switchedDevice = null;
        try { nativeOnDisconnected(); } catch (UnsatisfiedLinkError ignored) {}
        status("USB: disconnected (" + reason + ")");
    }

    private static void status(String s) {
        if (s.equals(lastStatus)) return;
        lastStatus = s;
        Log.d(TAG, s);
        try { nativeOnStatus(s); } catch (UnsatisfiedLinkError ignored) {}
    }
}
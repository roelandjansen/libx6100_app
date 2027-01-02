// SPDX-License-Identifier: GPL-3.0-or-later
//
// Operating screen: a NativeActivity running libradio.so. Before the
// native side starts it gets the profile, the rig files are copied out of
// the APK, and the foreground service is started so audio keeps running
// with the screen off. Leaving (back) disconnects.
//

package nl.pa3met.libx6100app;

import android.Manifest;
import android.app.NativeActivity;
import android.content.ClipData;
import android.content.ContentValues;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.graphics.Insets;
import android.media.AudioDeviceInfo;
import android.media.AudioManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.FileObserver;
import android.provider.MediaStore;
import android.util.Log;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.widget.Toast;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;

public class RadioActivity extends NativeActivity {

	private static final String TAG = "libx6100_app";

	static {
		System.loadLibrary("radio");
	}

	private static native void nativeSetProfile(String host, int port, String user, String pass, String name,
			int rxCodec, int rxRate, int latency, int txCodec, int txRate, String rigDir, boolean mic,
			int pttTimeout, boolean btMic, int micGain, boolean lanMod, int rxGain, String hostAlt);

	private boolean btRouted;

	//
	// Bluetooth headset as the mic (2026-11-15): a headset's mic is only used in call
	// mode, so the session runs in it with the headset as the call device; RX goes over
	// the call link too (narrower than media, enough for SSB). Without one: the phone's
	// mic, said so. Undone on leaving
	//
	@SuppressWarnings("deprecation")
	private boolean routeBluetooth() {
		AudioManager am = getSystemService(AudioManager.class);

		if (am == null)
			return false;
		am.setMode(AudioManager.MODE_IN_COMMUNICATION);
		if (Build.VERSION.SDK_INT >= 31) {
			for (AudioDeviceInfo d : am.getAvailableCommunicationDevices()) {
				int t = d.getType();

				if (t == AudioDeviceInfo.TYPE_BLUETOOTH_SCO || t == AudioDeviceInfo.TYPE_BLE_HEADSET) {
					if (am.setCommunicationDevice(d))
						return true;
				}
			}
			am.setMode(AudioManager.MODE_NORMAL);
			return false;
		}
		if (!am.isBluetoothScoAvailableOffCall()) {
			am.setMode(AudioManager.MODE_NORMAL);
			return false;
		}
		am.startBluetoothSco();
		am.setBluetoothScoOn(true);
		return true;
	}

	@SuppressWarnings("deprecation")
	private void unrouteBluetooth() {
		AudioManager am = getSystemService(AudioManager.class);

		if (am == null || !btRouted)
			return;
		if (Build.VERSION.SDK_INT >= 31) {
			am.clearCommunicationDevice();
		} else {
			am.setBluetoothScoOn(false);
			am.stopBluetoothSco();
		}
		am.setMode(AudioManager.MODE_NORMAL);
		btRouted = false;
	}

	private static native void nativeSetInsets(int top, int bottom);

	private static native int nativeGetRxGain();

	//
	// RX gain moved in the Volume popup (2026-12-12): into the values in use and the saved
	// connection with the same name, so the next connect starts with it
	//
	private void keepRxGain() {
		SharedPreferences p = getSharedPreferences("profile", MODE_PRIVATE);
		SharedPreferences store = getSharedPreferences("connections", MODE_PRIVATE);
		int gain = nativeGetRxGain();

		if (gain < 100 || gain > 1600 || gain == p.getInt("rx_gain", 100))
			return;
		p.edit().putInt("rx_gain", gain).apply();

		String label = p.getString("label", "");
		int n = store.getInt("count", 0);
		SharedPreferences.Editor ed = store.edit();

		for (int i = 0; i < n; i++) {
			if (store.getString("label_" + i, "").equals(label))
				ed.putInt("rx_gain_" + i, gain);
		}
		ed.apply();
	}

	@Override
	protected void onPause() {
		keepRxGain();
		super.onPause();
	}

	//
	// assets/rigs -> files/rigs, every start (small, keeps them in step with the APK)
	//
	private String copyRigs() {
		File dir = new File(getFilesDir(), "rigs");

		if (!dir.isDirectory() && !dir.mkdirs())
			Log.e(TAG, "cannot create " + dir);
		try {
			String[] names = getAssets().list("rigs");

			if (names != null) {
				byte[] buf = new byte[16384];

				for (String n : names) {
					try (InputStream in = getAssets().open("rigs/" + n);
							OutputStream out = new FileOutputStream(new File(dir, n))) {
						int len;

						while ((len = in.read(buf)) > 0)
							out.write(buf, 0, len);
					}
				}
			}
		} catch (IOException e) {
			Log.e(TAG, "copying rig files", e);
		}
		return dir.getAbsolutePath();
	}

	//
	// C4FM recordings (2027-01-03): the native side writes them in files/rec, each given its name
	// once it is complete. Then into the phone's Downloads, and Android's own choice of where to
	// send it
	//
	private FileObserver recs;		// kept: without it the watching ends

	private void watchRecordings() {
		File dir = new File(getFilesDir(), "rec");

		if (!dir.isDirectory() && !dir.mkdirs())
			Log.e(TAG, "cannot create " + dir);
		recs = new FileObserver(dir, FileObserver.MOVED_TO) {
			@Override
			public void onEvent(int event, String name) {
				if (name != null && name.endsWith(".wav"))
					shareRecording(new File(dir, name));
			}
		};
		recs.startWatching();
	}

	private void shareRecording(File f) {
		ContentValues v = new ContentValues();
		Uri to = null;

		v.put(MediaStore.MediaColumns.DISPLAY_NAME, f.getName());
		v.put(MediaStore.MediaColumns.MIME_TYPE, "audio/x-wav");
		v.put(MediaStore.MediaColumns.RELATIVE_PATH, Environment.DIRECTORY_DOWNLOADS);
		try {
			to = getContentResolver().insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, v);
			if (to == null)
				throw new IOException("no place in Downloads");
			try (InputStream in = new FileInputStream(f);
					OutputStream out = getContentResolver().openOutputStream(to)) {
				byte[] buf = new byte[16384];
				int len;

				if (out == null)
					throw new IOException("cannot write to Downloads");
				while ((len = in.read(buf)) > 0)
					out.write(buf, 0, len);
			}
			if (!f.delete())
				Log.w(TAG, "cannot delete " + f);
		} catch (IOException | RuntimeException e) {
			Log.e(TAG, "saving " + f, e);
			runOnUiThread(() -> Toast.makeText(this, "Recording not saved: " + e.getMessage(), Toast.LENGTH_LONG).show());
			return;
		}

		Intent send = new Intent(Intent.ACTION_SEND);

		send.setType("audio/x-wav");
		send.putExtra(Intent.EXTRA_STREAM, to);
		send.setClipData(ClipData.newRawUri(f.getName(), to));
		send.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
		runOnUiThread(() -> {
			Toast.makeText(this, "Saved in Downloads: " + f.getName(), Toast.LENGTH_LONG).show();
			if (!isFinishing() && !isDestroyed())
				startActivity(Intent.createChooser(send, f.getName()));
		});
	}

	@Override
	protected void onCreate(Bundle saved) {
		SharedPreferences p = getSharedPreferences("profile", MODE_PRIVATE);
		boolean mic = checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED;

		// Before the native side opens its streams: they follow the call device
		btRouted = mic && p.getBoolean("mic_bt", false) && routeBluetooth();
		if (mic && p.getBoolean("mic_bt", false) && !btRouted)
			Toast.makeText(this, "No Bluetooth headset: phone mic", Toast.LENGTH_LONG).show();

		nativeSetProfile(p.getString("host", ""), p.getInt("port", 50001), p.getString("user", ""),
				p.getString("pass", ""), p.getString("name", "android"), p.getInt("rx_codec", 0x04),
				p.getInt("rx_rate", 48000), p.getInt("latency", 150), p.getInt("tx_codec", 0x04),
				p.getInt("tx_rate", 48000), copyRigs(), mic, p.getInt("ptt_timeout", 300),
				btRouted, p.getInt("mic_gain", 100), p.getBoolean("lan_mod", true), p.getInt("rx_gain", 100),
				p.getString("host_alt", ""));

		Intent svc = new Intent(this, RadioService.class);
		svc.putExtra(RadioService.EXTRA_MIC, mic);
		startForegroundService(svc);
		watchRecordings();

		super.onCreate(saved);
		getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);

		// System bars: pass their heights so the screen lays out between them
		View decor = getWindow().getDecorView();
		decor.setOnApplyWindowInsetsListener((v, ins) -> {
			if (Build.VERSION.SDK_INT >= 30) {
				Insets b = ins.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());

				nativeSetInsets(b.top, b.bottom);
			} else {
				nativeSetInsets(ins.getSystemWindowInsetTop(), ins.getSystemWindowInsetBottom());
			}
			return v.onApplyWindowInsets(ins);
		});
		decor.requestApplyInsets();
	}

	@Override
	protected void onDestroy() {
		super.onDestroy();
		if (recs != null)
			recs.stopWatching();
		stopService(new Intent(this, RadioService.class));
		unrouteBluetooth();
	}
}

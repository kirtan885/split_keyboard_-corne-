package in.kirtan.bridge;

import android.app.*;
import android.content.*;
import android.hardware.usb.*;
import android.os.*;
import android.provider.Settings;
import android.view.*;
import android.widget.*;

public final class MainActivity extends Activity {
    private static final String ACTION="in.kirtan.bridge.USB_PERMISSION";
    private final Handler handler=new Handler(Looper.getMainLooper());
    private TextView status;
    private final Runnable refresh=new Runnable(){ public void run() { updateStatus(); handler.postDelayed(this,1000); }};
    private final BroadcastReceiver permissionReceiver=new BroadcastReceiver(){ public void onReceive(Context c,Intent i) { if(ACTION.equals(i.getAction())) updateStatus(); }};
    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        IntentFilter filter=new IntentFilter(ACTION);
        if(Build.VERSION.SDK_INT>=33) registerReceiver(permissionReceiver,filter,Context.RECEIVER_NOT_EXPORTED); else registerReceiver(permissionReceiver,filter);
        LinearLayout layout=new LinearLayout(this); layout.setOrientation(LinearLayout.VERTICAL); layout.setPadding(48,64,48,32);
        TextView title=new TextView(this); title.setText("Kirtan Music Bridge"); title.setTextSize(26); layout.addView(title);
        TextView info=new TextView(this); info.setText("Show Spotify on your keyboard OLED. Connect your keyboard with a USB data cable or OTG adapter."); info.setTextSize(16); info.setPadding(0,24,0,20); layout.addView(info);
        status=new TextView(this); status.setTextSize(16); status.setPadding(0,0,0,20); layout.addView(status);
        Button notification=new Button(this); notification.setText("1. Allow music access"); notification.setOnClickListener(v -> startActivity(new Intent(Settings.ACTION_NOTIFICATION_LISTENER_SETTINGS))); layout.addView(notification);
        Button connect=new Button(this); connect.setText("2. Connect keyboard"); connect.setOnClickListener(v -> requestKeyboard()); layout.addView(connect);
        TextView privacy=new TextView(this); privacy.setText("Music access uses Android notification access, which can expose all notifications. This app reads Spotify media metadata only and has no internet permission. Android may request USB permission again after reconnecting."); privacy.setTextSize(14); privacy.setPadding(0,30,0,0); layout.addView(privacy);
        setContentView(layout);
    }
    private void requestKeyboard() {
        UsbManager m=(UsbManager)getSystemService(USB_SERVICE); UsbDevice d=Bridge.find(m);
        if(d==null) { Toast.makeText(this,"Keyboard not found. Check the USB data cable or OTG adapter.",Toast.LENGTH_LONG).show(); return; }
        if(m.hasPermission(d)) { Toast.makeText(this,"Keyboard already connected",Toast.LENGTH_SHORT).show(); return; }
        Intent intent=new Intent(ACTION).setPackage(getPackageName());
        int flags=PendingIntent.FLAG_UPDATE_CURRENT | (Build.VERSION.SDK_INT>=31 ? PendingIntent.FLAG_MUTABLE : 0);
        m.requestPermission(d,PendingIntent.getBroadcast(this,0,intent,flags));
    }
    private void updateStatus() {
        UsbManager m=(UsbManager)getSystemService(USB_SERVICE); UsbDevice d=Bridge.find(m);
        status.setText("Music access: " + (Bridge.listenerEnabled(this)?"Allowed":"Not allowed") + "\nKeyboard: " + (d==null?"Not found":m.hasPermission(d)?"Connected and permitted":"Permission needed") + "\n" + Bridge.status);
    }
    @Override protected void onResume(){super.onResume(); handler.post(refresh);}
    @Override protected void onPause(){handler.removeCallbacks(refresh);super.onPause();}
    @Override protected void onDestroy(){unregisterReceiver(permissionReceiver);super.onDestroy();}
}

package in.kirtan.bridge;

import android.service.notification.NotificationListenerService;
import java.util.concurrent.*;

public final class MediaListener extends NotificationListenerService {
    private ScheduledExecutorService executor;
    @Override public void onListenerConnected() {
        super.onListenerConnected();
        if(executor!=null) executor.shutdownNow();
        executor=Executors.newSingleThreadScheduledExecutor();
        executor.scheduleWithFixedDelay(() -> {
            try { Bridge.update(getApplicationContext()); }
            catch (Exception e) { Bridge.status="Bridge error: " + e.getClass().getSimpleName(); }
        },0,1,TimeUnit.SECONDS);
    }
    @Override public void onListenerDisconnected() {
        if(executor!=null) executor.shutdownNow(); executor=null;
        Bridge.status="Music access disconnected";
        super.onListenerDisconnected();
    }
    @Override public void onDestroy() { if(executor!=null) executor.shutdownNow(); super.onDestroy(); }
}

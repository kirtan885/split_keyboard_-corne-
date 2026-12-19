package in.kirtan.bridge;

import android.content.*;
import android.hardware.usb.*;
import android.media.MediaMetadata;
import android.media.session.*;
import android.os.SystemClock;
import android.provider.Settings;
import java.nio.charset.StandardCharsets;
import java.text.Normalizer;
import java.util.*;

final class Bridge {
    static int selection=0, lastSeq=-1;
    static volatile String status = "Waiting for music access";
    static UsbDevice find(UsbManager m) {
        for (UsbDevice d : m.getDeviceList().values()) if (d.getVendorId()==0xFEED && d.getProductId()==0x4B36) return d;
        return null;
    }
    static boolean listenerEnabled(Context c) {
        String value = Settings.Secure.getString(c.getContentResolver(), "enabled_notification_listeners");
        if (value == null) return false;
        ComponentName wanted = new ComponentName(c, MediaListener.class);
        for (String x : value.split(":")) if (wanted.equals(ComponentName.unflattenFromString(x))) return true;
        return false;
    }
    static String safe(String s) {
        if (s == null) return "";
        return Normalizer.normalize(s, Normalizer.Form.NFKD).replaceAll("[^\\x20-\\x7E]", " ").replaceAll(" +", " ").trim();
    }
    static void putText(byte[] packet, int offset, String value) {
        String s = safe(value);
        if (s.length()>15) {
            s += "   ";
            int start=(int)((SystemClock.elapsedRealtime()/1200)%s.length());
            s=(s+s).substring(start,start+15);
        }
        byte[] bytes = String.format(java.util.Locale.US, "%-15s", s).getBytes(StandardCharsets.US_ASCII);
        System.arraycopy(bytes, 0, packet, offset, 15);
    }
    static void le(byte[] b, int off, long x) {
        x = Math.max(0, Math.min(x, 0xffffffffL));
        for(int i=0;i<4;i++) b[off+i]=(byte)(x >>> (8*i));
    }
    static void update(Context c) {
        UsbManager usb=(UsbManager)c.getSystemService(Context.USB_SERVICE);
        UsbDevice dev=find(usb);
        if(dev==null) { lastSeq=-1; status="Connect the keyboard with USB"; return; }
        if(!usb.hasPermission(dev)) { status="Open the app and allow USB access"; return; }
        MediaController spotify=null;
        try {
            MediaSessionManager sessions=(MediaSessionManager)c.getSystemService(Context.MEDIA_SESSION_SERVICE);
            for(MediaController x:sessions.getActiveSessions(new ComponentName(c, MediaListener.class)))
                if("com.spotify.music".equals(x.getPackageName())) { spotify=x; break; }
        } catch(SecurityException ex) { status="Allow notification access"; return; }
        String title="Open Spotify", artist="No active music"; long pos=0,duration=0; boolean playing=false;
        if(spotify!=null) {
            MediaMetadata md=spotify.getMetadata();
            if(md!=null) {
                String t=md.getString(MediaMetadata.METADATA_KEY_TITLE), a=md.getString(MediaMetadata.METADATA_KEY_ARTIST);
                if(t!=null) title=t; if(a!=null) artist=a;
                duration=Math.max(0,md.getLong(MediaMetadata.METADATA_KEY_DURATION));
            }
            PlaybackState p=spotify.getPlaybackState();
            if(p!=null) {
                playing=p.getState()==PlaybackState.STATE_PLAYING;
                pos=Math.max(0,p.getPosition());
                if(playing && p.getPosition()>=0 && p.getLastPositionUpdateTime()>0) pos+=(long)((SystemClock.elapsedRealtime()-p.getLastPositionUpdateTime())*p.getPlaybackSpeed());
                if(duration>0) pos=Math.min(pos,duration);
            }
        }
        UsbInterface iface=null; UsbEndpoint out=null, in=null;
        for(int i=0;i<dev.getInterfaceCount();i++) {
            UsbInterface candidate=dev.getInterface(i);
            if(candidate.getId()!=1 || candidate.getInterfaceClass()!=UsbConstants.USB_CLASS_HID || candidate.getInterfaceSubclass()!=0 || candidate.getInterfaceProtocol()!=0) continue;
            for(int j=0;j<candidate.getEndpointCount();j++) {
                UsbEndpoint ep=candidate.getEndpoint(j);
                if(ep.getType()==UsbConstants.USB_ENDPOINT_XFER_INT && ep.getMaxPacketSize()==32) {
                    if(ep.getDirection()==UsbConstants.USB_DIR_OUT) { iface=candidate; out=ep; }
                    else if(ep.getDirection()==UsbConstants.USB_DIR_IN) in=ep;
                }
            }
        }
        if(iface==null || in==null) { status="Keyboard raw HID interface not found"; return; }
        UsbDeviceConnection conn=usb.openDevice(dev);
        if(conn==null) { status="Unable to open keyboard"; return; }
        try {
            if(!conn.claimInterface(iface,true)) { status="Keyboard interface is busy"; return; }
            byte[] desc=new byte[256]; int n=conn.controlTransfer(0x81,0x06,0x2200,iface.getId(),desc,desc.length,1000);
            boolean found=false;
            for(int i=0;i+4<n;i++) if((desc[i]&255)==6 && (desc[i+1]&255)==0x60 && (desc[i+2]&255)==0xff && (desc[i+3]&255)==9 && (desc[i+4]&255)==0x61) found=true;
            if(!found) { status="Could not verify keyboard HID descriptor"; return; }
            byte[] song=new byte[32]; song[0]='S'; putText(song,1,title); putText(song,16,artist);
            byte[] progress=new byte[32]; progress[0]='P'; le(progress,1,pos/1000); le(progress,5,duration/1000); progress[9]=(byte)(playing?1:0);
            int a=conn.bulkTransfer(out,song,32,1000), b=conn.bulkTransfer(out,progress,32,1000);
            byte[] cmd=new byte[32];
            int received=conn.bulkTransfer(in,cmd,32,150);
            if(received==32 && cmd[0]=='C') {
                int seq=cmd[1]&255; char op=(char)cmd[2];
                List<MediaSession.QueueItem> queue=spotify==null ? null : spotify.getQueue();
                boolean usable=queue!=null && !queue.isEmpty();
                if(seq!=lastSeq) {
                    if(op=='O') selection=0;
                    else if(op=='U' && usable) selection=Math.max(0,selection-1);
                    else if(op=='D' && usable) selection=Math.min(queue.size()-1,selection+1);
                    else if(op=='P' && usable && spotify.getPlaybackState()!=null && (spotify.getPlaybackState().getActions() & PlaybackState.ACTION_SKIP_TO_QUEUE_ITEM)!=0) {
                        selection=Math.min(selection,queue.size()-1);
                        spotify.getTransportControls().skipToQueueItem(queue.get(selection).getQueueId());
                    }
                    lastSeq=seq;
                }
                byte[] ack=new byte[32]; ack[0]='A'; ack[1]=(byte)seq; conn.bulkTransfer(out,ack,32,1000);
            }
            List<MediaSession.QueueItem> q=spotify==null ? null : spotify.getQueue();
            PlaybackState ps=spotify==null ? null : spotify.getPlaybackState();
            boolean canSelect=q!=null && !q.isEmpty() && ps!=null && (ps.getActions() & PlaybackState.ACTION_SKIP_TO_QUEUE_ITEM)!=0;
            byte[] qr=new byte[32]; qr[0]='Q'; qr[1]=(byte)(canSelect?2:1);
            if(canSelect) {
                selection=Math.min(selection,q.size()-1); qr[2]=(byte)Math.min(255,selection); qr[3]=(byte)Math.min(255,q.size());
                for(int i=0;i<3;i++) {
                    int idx=selection+i-1; String item="";
                    if(idx>=0 && idx<q.size() && q.get(idx).getDescription().getTitle()!=null) item=safe(q.get(idx).getDescription().getTitle().toString());
                    if(item.length()>9) item=item.substring(0,9);
                    byte[] str=String.format(java.util.Locale.US,"%-9s",item).getBytes(StandardCharsets.US_ASCII);
                    System.arraycopy(str,0,qr,4+i*9,9);
                }
            }
            conn.bulkTransfer(out,qr,32,1000);
            status=(a==32 && b==32) ? (spotify==null ? "Connected • open Spotify" : "Connected • " + safe(title)) : "USB transfer failed; reconnect keyboard";
        } finally { conn.releaseInterface(iface); conn.close(); }
    }
}

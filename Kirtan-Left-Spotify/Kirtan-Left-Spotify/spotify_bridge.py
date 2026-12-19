"""Send Spotify Desktop's Windows media-session metadata to the QMK OLED."""
import asyncio
import unicodedata
import hid
from winrt.windows.media.control import GlobalSystemMediaTransportControlsSessionManager

VENDOR_ID = 0xFEED
PRODUCT_ID = 0x4B36
USAGE_PAGE = 0xFF60
USAGE = 0x61

def short_text(text):
    normalized = unicodedata.normalize("NFKD", text or "")
    readable = normalized.encode("ascii", "ignore").decode("ascii")
    return "".join(c if 32 <= ord(c) <= 126 else " " for c in readable)[:15].ljust(15)

def send_track(title, artist):
    devices = hid.enumerate(VENDOR_ID, PRODUCT_ID)
    interfaces = [
        device for device in devices
        if device["usage_page"] == USAGE_PAGE and device["usage"] == USAGE
    ]
    if len(interfaces) != 1:
        raise RuntimeError("Connect one left keyboard with the Spotify firmware.")
    report = b"\x00S" + short_text(title).encode("ascii") + short_text(artist).encode("ascii") + b"\x00"
    device = hid.device()
    try:
        device.open_path(interfaces[0]["path"])
        device.write(report)
    finally:
        device.close()

async def main():
    manager = await GlobalSystemMediaTransportControlsSessionManager.request_async()
    last_message = None
    while True:
        try:
            sessions = manager.get_sessions()
            spotify = next(
                (session for session in sessions
                 if "spotify" in session.source_app_user_model_id.lower()),
                None,
            )
            if spotify:
                properties = await spotify.try_get_media_properties_async()
                title = properties.title or "No track"
                artist = properties.artist or "Unknown artist"
            else:
                title, artist = "Spotify not", "detected"
            send_track(title, artist)
            message = f"{title} - {artist}"
        except Exception as error:
            message = f"Waiting: {error}"
        if message != last_message:
            print(message, flush=True)
            last_message = message
        await asyncio.sleep(2)

if __name__ == "__main__":
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        print("Stopped.")


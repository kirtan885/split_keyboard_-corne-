"""Send Spotify Desktop's Windows media-session metadata to the QMK OLED."""
import asyncio
import ctypes
from ctypes import wintypes
from datetime import datetime, timezone
import logging
from logging.handlers import RotatingFileHandler
from pathlib import Path
import struct
import unicodedata

import hid
from winrt.windows.media.control import GlobalSystemMediaTransportControlsSessionManager

VENDOR_ID, PRODUCT_ID = 0xFEED, 0x4B36
USAGE_PAGE, USAGE = 0xFF60, 0x61
LOGGER = logging.getLogger("keyboard_bridge")


def single_instance():
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateMutexW.argtypes = (wintypes.LPVOID, wintypes.BOOL, wintypes.LPCWSTR)
    kernel.CreateMutexW.restype = wintypes.HANDLE
    handle = kernel.CreateMutexW(None, False, "Local\\KirtanKeyboardSpotifyBridge")
    if not handle:
        raise ctypes.WinError(ctypes.get_last_error())
    if ctypes.get_last_error() == 183:
        return None
    return handle


def clean(text):
    value = unicodedata.normalize("NFKD", text or "")
    value = value.encode("ascii", "ignore").decode("ascii")
    return "".join(c if 32 <= ord(c) <= 126 else " " for c in value).strip()


def scroll(text, tick):
    text = clean(text)
    if len(text) <= 15:
        return text.ljust(15).encode("ascii")
    text += "   "
    index = (tick // 2) % len(text)
    return (text + text)[index:index + 15].encode("ascii")


def make_reports(title, artist, position, duration, playing, tick):
    title_report = b"S" + scroll(title, tick) + scroll(artist, tick) + b"\0"
    position = max(0, min(int(position), 0xFFFFFFFF))
    duration = max(0, min(int(duration), 0xFFFFFFFF))
    progress_report = (b"P" + struct.pack("<IIB", position, duration, int(playing))).ljust(32, b"\0")
    assert len(title_report) == len(progress_report) == 32
    return title_report, progress_report


def send_reports(reports):
    matches = [d for d in hid.enumerate(VENDOR_ID, PRODUCT_ID)
               if d["usage_page"] == USAGE_PAGE and d["usage"] == USAGE]
    if len(matches) != 1:
        raise RuntimeError("Connect exactly one Kirtan music-mode keyboard.")
    device = hid.device()
    try:
        device.open_path(matches[0]["path"])
        for report in reports:
            if device.write(b"\0" + report) != 33:
                raise RuntimeError("The keyboard did not accept the complete USB report.")
    finally:
        device.close()


def timeline_position(timeline, is_playing):
    start = timeline.start_time.total_seconds()
    duration = max(0, timeline.end_time.total_seconds() - start)
    position = max(0, timeline.position.total_seconds() - start)
    if is_playing:
        updated = timeline.last_updated_time
        if updated.tzinfo is None:
            updated = updated.replace(tzinfo=timezone.utc)
        position += max(0, (datetime.now(timezone.utc) - updated).total_seconds())
    if duration:
        position = min(position, duration)
    return position, duration


async def main():
    manager = await GlobalSystemMediaTransportControlsSessionManager.request_async()
    previous_error = None
    tick = 0
    while True:
        try:
            sessions = manager.get_sessions() or []
            spotify = next((s for s in sessions if "spotify" in s.source_app_user_model_id.lower()), None)
            if spotify:
                properties = await spotify.try_get_media_properties_async()
                playback = spotify.get_playback_info()
                is_playing = bool(playback and int(playback.playback_status) == 4)
                try:
                    position, duration = timeline_position(spotify.get_timeline_properties(), is_playing)
                except (AttributeError, TypeError, OverflowError):
                    position, duration = 0, 0
                title = properties.title or "No track"
                artist = properties.artist or "Unknown artist"
            else:
                title, artist = "Open Spotify", "No session"
                position, duration, is_playing = 0, 0, False
            send_reports(make_reports(title, artist, position, duration, is_playing, tick))
            if previous_error:
                LOGGER.info("Keyboard connection restored")
            previous_error = None
            tick += 1
        except Exception as error:
            message = str(error)
            if message != previous_error:
                LOGGER.warning("%s", message)
                previous_error = message
        await asyncio.sleep(1)


if __name__ == "__main__":
    logging.basicConfig(
        level=logging.INFO,
        handlers=[RotatingFileHandler(Path(__file__).with_name("bridge.log"), maxBytes=100000, backupCount=1, encoding="utf-8")],
        format="%(asctime)s %(levelname)s %(message)s",
    )
    try:
        mutex = single_instance()
        if mutex:
            asyncio.run(main())
        else:
            LOGGER.info("Bridge is already running")
    except Exception:
        LOGGER.exception("Bridge stopped")

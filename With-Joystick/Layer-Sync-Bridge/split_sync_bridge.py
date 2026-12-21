"""Sync QMK layers and one-shot state between Kirtan's standalone USB halves via Raw HID."""
import ctypes
from ctypes import wintypes
import logging
from logging.handlers import RotatingFileHandler
from pathlib import Path
import time

import hid

VENDOR_ID = 0xFEED
LEFT_PID = 0x4B36
RIGHT_PID = 0x4B38
USAGE_PAGE = 0xFF60
USAGE = 0x61

LOGGER = logging.getLogger("split_sync")


def acquire_single_instance():
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateMutexW.argtypes = (wintypes.LPVOID, wintypes.BOOL, wintypes.LPCWSTR)
    kernel.CreateMutexW.restype = wintypes.HANDLE
    handle = kernel.CreateMutexW(None, False, "Local\\KirtanSplitSyncBridge")
    if not handle:
        raise ctypes.WinError(ctypes.get_last_error())
    if ctypes.get_last_error() == 183:
        return None
    return handle


def open_raw_hid(pid):
    matches = [
        d for d in hid.enumerate(VENDOR_ID, pid)
        if d["usage_page"] == USAGE_PAGE and d["usage"] == USAGE
    ]
    if not matches:
        return None
    dev = hid.device()
    dev.open_path(matches[0]["path"])
    dev.set_nonblocking(1)
    return dev


def send_packet(dev, pkt):
    if dev is None:
        return False
    padded = bytes(pkt[:32]).ljust(32, b"\0")
    written = dev.write(b"\0" + padded)
    if written != 33:
        raise OSError(f"HID write returned {written}")
    return True


def close_quietly(dev):
    if dev is not None:
        try:
            dev.close()
        except Exception:
            pass


def main():
    left = None
    right = None
    last_left_layer = bytes([ord("L"), 0]).ljust(32, b"\0")
    last_right_layer = bytes([ord("L"), 0]).ljust(32, b"\0")
    last_scan = 0.0

    LOGGER.info("Split sync bridge started (left=0x%04X, right=0x%04X)", LEFT_PID, RIGHT_PID)

    while True:
        now = time.monotonic()
        if (left is None or right is None) and (now - last_scan >= 0.5):
            last_scan = now
            if left is None:
                try:
                    left = open_raw_hid(LEFT_PID)
                    if left is not None:
                        LOGGER.info("Connected Left half (0x%04X)", LEFT_PID)
                        send_packet(left, b"R")
                        send_packet(left, last_right_layer)
                except Exception as exc:
                    close_quietly(left)
                    left = None
                    LOGGER.debug("Left open failed: %s", exc)
            if right is None:
                try:
                    right = open_raw_hid(RIGHT_PID)
                    if right is not None:
                        LOGGER.info("Connected Right half (0x%04X)", RIGHT_PID)
                        send_packet(right, b"R")
                        send_packet(right, last_left_layer)
                except Exception as exc:
                    close_quietly(right)
                    right = None
                    LOGGER.debug("Right open failed: %s", exc)

        if left is not None:
            try:
                while True:
                    raw = left.read(32)
                    if not raw:
                        break
                    if raw[0] in (ord("L"), ord("K")):
                        pkt = bytes(raw).ljust(32, b"\0")
                        if raw[0] == ord("L"):
                            last_left_layer = pkt
                        if right is not None:
                            try:
                                send_packet(right, pkt)
                            except Exception as exc:
                                LOGGER.info("Right half disconnected: %s", exc)
                                close_quietly(right)
                                right = None
            except Exception as exc:
                LOGGER.info("Left half disconnected: %s", exc)
                close_quietly(left)
                left = None
                if right is not None:
                    try:
                        last_left_layer = bytes([ord("L"), 0]).ljust(32, b"\0")
                        send_packet(right, last_left_layer)
                    except Exception:
                        close_quietly(right)
                        right = None

        if right is not None:
            try:
                while True:
                    raw = right.read(32)
                    if not raw:
                        break
                    if raw[0] in (ord("L"), ord("K")):
                        pkt = bytes(raw).ljust(32, b"\0")
                        if raw[0] == ord("L"):
                            last_right_layer = pkt
                        if left is not None:
                            try:
                                send_packet(left, pkt)
                            except Exception as exc:
                                LOGGER.info("Left half disconnected: %s", exc)
                                close_quietly(left)
                                left = None
            except Exception as exc:
                LOGGER.info("Right half disconnected: %s", exc)
                close_quietly(right)
                right = None
                if left is not None:
                    try:
                        last_right_layer = bytes([ord("L"), 0]).ljust(32, b"\0")
                        send_packet(left, last_right_layer)
                    except Exception:
                        close_quietly(left)
                        left = None

        time.sleep(0.002 if (left is not None and right is not None) else 0.05)


if __name__ == "__main__":
    log_path = Path(__file__).with_name("split_sync.log")
    logging.basicConfig(
        level=logging.INFO,
        format="%(asctime)s %(levelname)s %(message)s",
        handlers=[
            RotatingFileHandler(log_path, maxBytes=262144, backupCount=2, encoding="utf-8"),
            logging.StreamHandler(),
        ],
    )
    mutex = acquire_single_instance()
    if mutex is not None:
        main()

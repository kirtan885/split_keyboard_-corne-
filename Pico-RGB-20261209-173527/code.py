import time
import digitalio
import microcontroller
import usb_cdc
from neopixel_write import neopixel_write

led = digitalio.DigitalInOut(microcontroller.pin.GPIO23)
led.switch_to_output(value=False)

def show(r, g, b):
    neopixel_write(led, bytearray((g, r, b)))

for rgb in ((96, 0, 0), (0, 96, 0), (0, 0, 96)):
    show(*rgb)
    time.sleep(1)

port = usb_cdc.data
line = bytearray()
while True:
    if not port.in_waiting:
        time.sleep(0.005)
        continue
    char = port.read(1)
    if char == b"\n":
        try:
            if len(line) != 7 or line[0] != 35:
                raise ValueError()
            rgb = [int(bytes(line[i:i+2]), 16) for i in (1, 3, 5)]
            show(*rgb)
            port.write(b"OK " + bytes(line) + b"\n")
        except ValueError:
            port.write(b"ERR\n")
        line = bytearray()
    elif len(line) < 8:
        line.extend(char)

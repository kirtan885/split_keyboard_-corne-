import time
import busio
import digitalio
import displayio
import i2cdisplaybus
import microcontroller
import adafruit_displayio_ssd1306

displayio.release_displays()
i2c = busio.I2C(microcontroller.pin.GPIO5, microcontroller.pin.GPIO4)
while not i2c.try_lock():
    time.sleep(0.01)
addresses = i2c.scan()
i2c.unlock()
if 0x3C in addresses:
    address = 0x3C
elif 0x3D in addresses:
    address = 0x3D
else:
    raise RuntimeError("OLED not found at 0x3C or 0x3D. Check wiring.")
bus = i2cdisplaybus.I2CDisplayBus(i2c, device_address=address)
display = adafruit_displayio_ssd1306.SSD1306(bus, width=128, height=64)

button = digitalio.DigitalInOut(microcontroller.pin.GPIO24)
button.switch_to_input(pull=digitalio.Pull.UP)

bitmap = displayio.Bitmap(128, 64, 2)
palette = displayio.Palette(2)
palette[0] = 0x000000
palette[1] = 0xFFFFFF
for x in range(128):
    bitmap[x, 0] = 1
    bitmap[x, 63] = 1
for y in range(64):
    bitmap[0, y] = 1
    bitmap[127, y] = 1

background = displayio.TileGrid(bitmap, pixel_shader=palette)
square_bitmap = displayio.Bitmap(12, 12, 1)
square_palette = displayio.Palette(1)
square_palette[0] = 0xFFFFFF
square = displayio.TileGrid(square_bitmap, pixel_shader=square_palette, x=5, y=25)
group = displayio.Group()
group.append(background)
group.append(square)
display.root_group = group

direction = 1
paused = False
previous_pressed = False
while True:
    pressed = not button.value
    if pressed and not previous_pressed:
        paused = not paused
    previous_pressed = pressed
    if not paused:
        square.x += direction
        if square.x >= 115 or square.x <= 1:
            direction = -direction
    time.sleep(0.03)

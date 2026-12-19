# Breadboard thermometer with NTC and DS18B20

## Project description

This is a double thermometer project with the CH32V003 microcontroller. Screen shows two temperature sensors readings, five (5) seconds each.

It is programmed via VSCode and PlatformIO extension. Uses a 0.49” OLED display and two temperature sensors: a 10k Ohm NTC thermistor and a one-wire DS18b20.

Official repository: [https://github.com/FritzenLab/Breadboard-thermometer-double-sensor-ds18b20](https://github.com/FritzenLab/Breadboard-thermometer-double-sensor-ds18b20 "smartCard-inline")

Largely based on this simpler and very similar project: [https://github.com/FritzenLab/breadboard-thermometer-CH32V003](https://github.com/FritzenLab/breadboard-thermometer-CH32V003 "smartCard-inline")  which features a single 10k NTC thermistor.

P.S: check the latter for info on how to configure and program the CH32V003.

## Necessary materials and software

- VSCode with PlatformIO extension
- Python installed and on path
- WCH-LinkUtility (I use V3.10) if chip not responding to VSCode programming
- CH32V003 microcontroller (SOIC-8)
- 0.49” OLED display
- 10k NTC thermistor + 10k Ohm 0805 SMD resistor
- DS18b20 sensor + 4.7k Ohm resistor

## Schematic diagram and assembly

I created a printed circuit board for the project, but you do not need to. It is enough a way to access the CH32V003 SMD (SOIC-8) pins.

![breadboard-thermometer-double-sensors-schematic-diagram-snapshot.png](breadboard-thermometer-double-sensors-schematic-diagram-snapshot.png)

![20261218_234141.jpg](20261218_234141.jpg)

Pinout:

- OLED: SDA on PC1 (Pin 5 of SOIC-8 uC), SCL on PC2 (pin 6)
- NTC thermistor on PA2 (pin 3, ADC channel 0)
- Programming on PD1 (SWIO), which is shared physically with PD4 (same pin) for the DS18b20 sensor.

## Firmware

Largely made with help from Claude and ChatGPT. Check “main.c” “at /thermometer-ntc-and-ds18b20-firmware-r00/src”.

## Software

There is a Python file called “pre_upload.py” inside “/thermometer-ntc-and-ds18b20-firmware-r00“ (alongside “platformio.ini” file) to help reset the microcontroller before programming it.

That is necessary since programming pin of the CH32V003 (PC1) is shared (same physical pin) as the IO (PC4) for the DS18b20 reading.

## Building details

As stated, you have to figure a way to access all CH32V003 SMD (SOIC-8) pins. I made a custom PCB for (initially) a breadboard voltmeter, that is now being used as this double thermometer.

## Testing details

After opening the project folder on VScode, with the PlatformIO pluging installed, upload the code to your microcontroller. To do that, click the right arrow → “PlatformIO:upload” button at the bottom of the screen.

In a couple of seconds the OLED screen will alternate (every 5 seconds):

![screen-design-idea.png](screen-design-idea.png)

## References

Initial project idea (hardware base): breadboard voltmeter from Curious Scientist [https://curiousscientist.tech/blog/breadboard-voltmeter](https://curiousscientist.tech/blog/breadboard-voltmeter "smartCard-inline")  . I made a version of my own (just loosely based on the original): [https://github.com/FritzenLab/breadboard-voltmeter](https://github.com/FritzenLab/breadboard-voltmeter "smartCard-inline")

---

## License

This project is provided for educational and personal use.

If you use or adapt it, a reference is always appreciated.

## Author

**Clóvis Fritzen**
[Linkedin](https://www.linkedin.com/in/clovis-fritzen-5a841220/)

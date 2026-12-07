place("U1", 24.8, 13.0, 180, "B")
align("U1", "Fab", y1=H / 2, cx=24.8)
place("J3", -27.0, 22.0, 0, "B")
align("J3", "CrtYd", y1=H / 2)
place("SW1", -38.0, 10.0, 90, "B")
align("SW1", "SilkS", x0=-W / 2, cy=10.0)

# everything soldered sits on the back so it can be reflowed on a hotplate in one go; the front only has the buttons,
# speaker and ZIF, soldered by hand afterwards
BACK = {
    # charger / power path beside USB, CC resistors right under the receptacle's CC pins
    "R30": (-29.6, 14.2, 90), "R31": (-27.0, 14.2, 90), "C8": (-19.6, 24.6, 0),
    "U5": (-17.5, 20.0, 0), "R10": (-11.0, 21.2, 0), "C9": (-11.0, 18.3, 0),
    "D2": (-8.8, 24.6, 0), "Q4": (-3.2, 24.4, 0), "BT1": (-3.5, 15.6, 0),
    "TP9": (-12.0, 15.4, 0), "TP12": (-10.0, 15.4, 0), "TP11": (-8.0, 15.4, 0),
    # battery divider at the module's ADC pin
    "R24": (8.2, 17.2, 90), "R25": (10.8, 17.2, 90), "C10": (13.4, 17.2, 90),
    # buck left of the module (under the cell); its output crosses to the module's 3V3 pin
    "C1": (1.5, 10.5, 90), "U3": (5.5, 10.5, 0), "L1": (10.5, 10.5, 0), "C2": (10.5, 5.6, 0),
    "R18": (5.0, 6.6, 0), "R19": (5.0, 3.9, 0),
    # backlight driver between the ZIF's LED pins and the module's LCD_BL pin
    # display 3V3 decoupling at the ZIF
    "C5": (-2.6, 3.6, 90),
    "R29": (1.5, 0.0, 90), "Q3": (6.0, 0.0, 0), "R28": (10.0, 0.0, 90), "R27": (12.6, 0.0, 90),
    # decoupling + EN at the module's supply pins
    "C4": (35.9, 17.45, 90), "C13": (38.3, 17.45, 90), "R9": (40.7, 17.45, 90), "C3": (37.2, 13.7, 0), "C6": (38.2, 2.6, 0),
    "J4": (40.2, -4.0, 180),
    # amp behind the speaker
    "U4": (27.0, -14.2, 0), "C11": (33.6, -12.6, 0), "C12": (33.6, -15.8, 0), "R26": (19.6, -14.2, 0),
    "TP7": (17.0, -9.0, 0), "TP8": (19.0, -9.0, 0), "TP10": (21.0, -9.0, 0),
}
for ref, (x, y, rot) in BACK.items():
    place(ref, x, y, rot, "B")

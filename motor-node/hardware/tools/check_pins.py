"""Checks the MCU pin assignment against the KiCad symbol.

For every MCU net, the pin it lands on (from the generated mcu sheet's
netlist intent) must have the expected port name, and the required
alternate function must exist on that pin in MCU_ST_STM32G0:STM32G0B1CBTx.
The symbol's alternates come from ST's pin data, so this catches a wrong pin
number or a function that is not available on that pin.

    python3 tools/check_pins.py        (exit code 1 on any problem)
"""
import os
import sys

PRJ = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(PRJ, 'tools'))
import sch  # noqa: E402

# net -> (port name on the pin, required alternate functions; [] = plain GPIO is enough).
# Pins with a remap option are named 'PA9/PA11' in the symbol and their
# alternates carry the port, e.g. 'USB_DM (PA11)': the function must belong to the port.
EXPECT = {
    'ID0': ('PC13', []), 'ID1': ('PC14', []),
    'HSE_IN': ('PF0', ['RCC_OSC_IN']), 'HSE_OUT': ('PF1', ['RCC_OSC_OUT']),
    'NRST': ('PF2', []),
    'VM_SENSE': ('PA0', ['ADC1_IN0']), 'NTC': ('PA1', ['ADC1_IN1']),
    'TMC_UART': ('PA2', ['USART2_TX']), 'ENC_OUT': ('PA3', ['ADC1_IN3', 'TIM15_CH2']),
    'TMC_INDEX': ('PA5', ['TIM2_ETR']), 'TMC_STEP': ('PA6', ['TIM3_CH1']), 'TMC_DIR': ('PA7', []),
    'TMC_DIAG': ('PB0', []), 'TMC_EN_N': ('PB1', []),
    'AUX_SCL': ('PB13', ['I2C2_SCL']), 'AUX_SDA': ('PB14', ['I2C2_SDA']),
    'DBG_TX': ('PA9', ['USART1_TX']), 'DBG_RX': ('PA10', ['USART1_RX']),
    'LED_STATUS': ('PC6', []), 'LED_FAULT': ('PC7', []),
    'USB_DM': ('PA11', ['USB_DM']), 'USB_DP': ('PA12', ['USB_DP']),
    'SWDIO': ('PA13', ['SYS_SWDIO']), 'SWCLK': ('PA14', ['SYS_SWCLK']),
    'CAN_S': ('PB3', []), 'ENC_DIR': ('PB5', []),
    'ENC_SCL': ('PB6', ['I2C1_SCL']), 'ENC_SDA': ('PB7', ['I2C1_SDA']),
    'CAN_RX': ('PB8', ['FDCAN1_RX']), 'CAN_TX': ('PB9', ['FDCAN1_TX']),
}
POWER = {'+3V3': {'VBAT', 'VREF+', 'VDD'}, 'GND': {'VSS'}}


def main():
    import gen_schematic as g          # builds the sheets in memory (does not write files)
    mcu = next(sh for sh in g.sheets if sh.s.name == 'mcu')
    assign = {pin: net for (ref, pin), net in mcu.s.intent.items() if ref == 'U1'}
    sym = sch.get_symbol('MCU_ST_STM32G0:STM32G0B1CBTx', {})
    pins = {}
    for u in sch.children(sym, 'symbol'):
        for p in sch.children(u, 'pin'):
            pins[str(sch.child(p, 'number')[1])] = (str(sch.child(p, 'name')[1]),
                                                    {str(a[1]) for a in sch.children(p, 'alternate')})
    bad = 0
    seen = set()
    for pin, net in sorted(assign.items(), key=lambda kv: int(kv[0])):
        name, alts = pins[pin]
        if net in POWER:
            if name not in POWER[net]:
                bad += 1; print(f'pin {pin} {name}: {net} on a non-supply pin')
            continue
        if net not in EXPECT:
            bad += 1; print(f'pin {pin} {name}: net {net} has no expectation in check_pins.py'); continue
        port, funcs = EXPECT[net]
        seen.add(net)
        if port not in name.split('/'):   # remappable pins are named e.g. 'PA9/PA11'
            bad += 1; print(f'pin {pin}: {net} expected on {port}, symbol pin is {name}')
        for fn in funcs:
            if fn not in alts and f'{fn} ({port})' not in alts:
                bad += 1; print(f'pin {pin} {name}: {net} needs {fn}, not among {sorted(alts)}')
        print(f'ok  pin {pin:>2} {name:<14} {net:<11} {" ".join(funcs)}')
    for net in sorted(set(EXPECT) - seen):
        bad += 1; print(f'{net}: expected but not connected to U1')
    print(f'check_pins: {len(assign)} connected pins, {bad} problems')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())

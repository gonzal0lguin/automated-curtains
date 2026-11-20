"""Generates the motor node schematic and checks the exported netlist against
the intended pin->net map.

    python3 tools/gen_schematic.py

Output: motor-node.kicad_sch (root sheet with one sheet symbol per block)
and one A4 sub-sheet per block: power, mcu, usb, can, driver, encoder, aux.

WARNING: running this OVERWRITES all those files, including edits made in
KiCad afterwards. KiCad must be closed.

Every pin gets a short wire stub with a label or power symbol, so the
connectivity is readable from labels alone. Nets that appear on more than one
sheet become global labels. Parts are placed by a simple row packer.

Nets follow doc/pinmap.md and doc/design-notes.md; check those first when
changing anything here. LCSC part numbers are left for later (BOM).
"""
import math
import os
import subprocess
import sys
import tempfile

PRJ = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(PRJ, 'tools'))
import sch  # noqa: E402
from sch import Sch, Q, check_netlist, add_sheet, sym_pins, tf, children, child, POWER  # noqa: E402

NAME = 'motor-node'
LIBS = {'motor-node': f'{PRJ}/lib/motor-node.kicad_sym'}
DATE = '2026-11-20'
REV = 'draft'

# ---------- footprints ----------
R0603 = 'Resistor_SMD:R_0603_1608Metric'
R1206 = 'Resistor_SMD:R_1206_3216Metric'
C0603 = 'Capacitor_SMD:C_0603_1608Metric'
C0805 = 'Capacitor_SMD:C_0805_2012Metric'
C1206 = 'Capacitor_SMD:C_1206_3216Metric'
LED0603 = 'LED_SMD:LED_0603_1608Metric'
SOD123 = 'Diode_SMD:D_SOD-123'
TP = 'TestPoint:TestPoint_Pad_D1.0mm'
SW = 'Button_Switch_SMD:SW_SPST_PTS810'
JP2 = 'Jumper:SolderJumper-2_P1.3mm_Open_RoundedPad1.0x1.5mm'
JP3 = 'Jumper:SolderJumper-3_P1.3mm_Bridged123_RoundedPad1.0x1.5mm'
MICROFIT = 'Connector_Molex:Molex_Micro-Fit_3.0_43045-0421_2x02-1MP_P3.00mm_Horizontal'

# ---------- layout ----------
GRID = 2.54
CH = 1.05          # approx. label character width (mm) at 1.27 mm font


def snap(v):
    return round(math.ceil(v / GRID) * GRID, 4)


class Sheet:
    """Sch wrapper with a row packer: parts go left to right, wrapping into rows."""

    def __init__(self, name, page, title, paper='A4'):
        self.s = Sch(NAME, LIBS, paper=paper, name=name, page=page)
        self.title = title
        w, h = {'A4': (297, 210), 'A3': (420, 297)}[paper]
        self.W, self.H = w, h
        self.x0, self.x, self.y, self.row_h = 12.7, 12.7, 30.48, 0
        self.s.title = ['title_block', ['title', Q(f'Motor node - {name}')], ['date', Q(DATE)], ['rev', Q(REV)],
                        ['company', Q('motor-node')]]
        self.s.text(title.upper(), 12.7, 12.7, size=2.5, bold=True)

    def bbox(self, lib_id, rot, nets, stub):
        """extent (minx, miny, maxx, maxy) relative to the symbol origin, labels included"""
        sym = self.s.lib(lib_id)
        pins = sym_pins(sym)
        xs, ys = [], []
        for num, (px, py, ang, _n, _t) in pins.items():
            dx, dy = tf(rot, px, py)
            xs.append(dx); ys.append(dy)
            net = nets.get(num, nets.get(int(num) if num.isdigit() else num))
            L = stub
            if isinstance(net, tuple):
                net, L = net
            if net in (None, 'NC') or net.startswith('~'):
                continue
            ox, oy = tf(rot, -math.cos(math.radians(ang)), -math.sin(math.radians(ang)))
            ox, oy = round(ox), round(oy)
            ex, ey = dx + ox * L, dy + oy * L
            if net in POWER:
                xs += [ex - 2, ex + 2 + CH * len(net)]
                ys += [ey - 5, ey + 5]
            else:
                tl = CH * len(net) + 4
                xs += [ex, ex - tl if ox == -1 else ex + tl]
                ys += [ey - 1.5, ey + 1.5]
        # symbol body from its graphics (rectangles / polylines), coarse
        for u in children(sym, 'symbol'):
            for g in u:
                if isinstance(g, list) and g[0] == 'rectangle':
                    for k in ('start', 'end'):
                        p = child(g, k)
                        dx, dy = tf(rot, float(p[1]), -float(p[2]))
                        xs.append(dx); ys.append(dy)
        return min(xs), min(ys), max(xs), max(ys)

    def add(self, ref, lib_id, value, fp, nets, rot=0, stub=2.54, side=False, newrow=False, **kw):
        """place a part at the next free spot. side=True puts ref/value to the right (2-pin parts)."""
        nets = {str(k): v for k, v in nets.items()}
        x0, y0, x1, y1 = self.bbox(lib_id, rot, nets, stub)
        bx0, by0, by1 = x0, y0, y1
        if side:
            x1 += CH * max(len(ref), len(value)) + 3
        else:
            y0 -= 4; y1 += 4      # ref above, value below
        w, h = x1 - x0 + 2.54, y1 - y0 + 2.54
        if newrow or self.x + w > self.W - 12.7:
            self.x, self.y, self.row_h = self.x0, self.y + self.row_h, 0
        X, Y = snap(self.x - x0), snap(self.y - y0)
        assert Y + y1 < self.H - 40, f'{self.title}: page full at {ref}'
        if side:
            kw.setdefault('refpos', (X + 2.54, Y - 1.27))
            kw.setdefault('valpos', (X + 2.54, Y + 1.27))
        else:
            kw.setdefault('refpos', (snap(X + bx0), Y + by0 - 1.27))
            kw.setdefault('valpos', (snap(X + bx0), Y + by1 + 2.54))
        self.s.add(ref, lib_id, value, fp, X, Y, rot, nets, stub=stub, **kw)
        self.x = X + x1 + 2.54
        self.row_h = max(self.row_h, Y + y1 + 2.54 - self.y)
        return X, Y

    def column(self):
        """continue in a column to the right of everything placed so far (after a tall part)"""
        self.x0 = self.x
        self.row_h = 0

    def row(self):
        self.x, self.y, self.row_h = self.x0, self.y + self.row_h + 2.54, 0

    def flag(self, net):
        """PWR_FLAG on a net (power symbol or label) at the next free spot"""
        X, Y = snap(self.x + 2.54), snap(self.y + 7.62)
        if self.x + 25 > self.W - 12.7:
            self.row()
            X, Y = snap(self.x + 2.54), snap(self.y + 7.62)
        self.s.wire((X, Y), (X, Y + 2.54))
        self.s.flag(X, Y)
        if net in POWER:
            self.s.power(net, X, Y + 2.54, 0 if net == 'GND' else 180)
        else:
            self.s.label(net, X, Y + 2.54)
        self.x = X + CH * len(net) + 8
        self.row_h = max(self.row_h, 15)

    def notes(self, text):
        self.row()
        self.s.text(text, self.x0, self.y + 2.54)


def R(sh, ref, val, n1, n2, fp=R0603, **kw):
    return sh.add(ref, 'Device:R', val, fp, {1: n1, 2: n2}, side=True, **kw)


def C(sh, ref, val, n1, n2, fp=C0603, **kw):
    return sh.add(ref, 'Device:C', val, fp, {1: n1, 2: n2}, side=True, **kw)


def TPT(sh, ref, net):
    return sh.add(ref, 'Connector:TestPoint', net, TP, {1: net}, side=True)


# =====================================================================
sheets = []

# ---------------- power ----------------
p = Sheet('power', 2, 'Power: bus input, protection, 5 V buck, 3.3 V LDO')
sheets.append(p)
for ref, title in (('J1', 'BUS IN'), ('J2', 'BUS OUT')):
    p.add(ref, 'Connector_Generic:Conn_02x02_Top_Bottom', f'{title} Micro-Fit 2x2', MICROFIT,
          {1: 'VM_BUS', 2: 'GND', 3: 'CANH', 4: 'CANL'})
p.add('F1', 'Device:Polyfuse', '1.5A hold 30V', 'Fuse:Fuse_1812_4532Metric', {1: 'VM_BUS', 2: 'VM_FUSED'},
      side=True)
p.add('Q1', 'Transistor_FET:Q_PMOS_GSD', 'Si2319CDS -40V', 'Package_TO_SOT_SMD:SOT-23',
      {1: 'Q1_G', 2: 'VM', 3: 'VM_FUSED'})
R(p, 'R1', '10k', 'Q1_G', 'GND')
p.add('D4', 'Device:D_Zener', '12V zener', SOD123, {1: 'VM', 2: 'Q1_G'}, rot=90, side=True)
p.add('D1', 'Device:D_Zener', 'SMBJ15A TVS', 'Diode_SMD:D_SMB', {1: 'VM', 2: 'GND'}, rot=90, side=True)
p.add('C1', 'Device:C_Polarized', '100uF 35V', 'Capacitor_SMD:CP_Elec_6.3x7.7', {1: 'VM', 2: 'GND'}, side=True)
R(p, 'R2', '100k 1%', 'VM', 'VM_SENSE')
R(p, 'R3', '10k 1%', 'VM_SENSE', 'GND')
C(p, 'C2', '100nF', 'VM_SENSE', 'GND')
p.row()
p.add('U2', 'Regulator_Switching:AP63205WU', 'AP63205WU', 'Package_TO_SOT_SMD:TSOT-23-6',
      {1: '+5V', 2: 'VM', 3: 'VM', 4: 'GND', 5: 'BUCK_SW', 6: 'BUCK_BST'})
C(p, 'C3', '100nF', 'BUCK_BST', 'BUCK_SW')
p.add('L1', 'Device:L', '4.7uH Isat>=1.5A', 'Inductor_SMD:L_Changjiang_FNR4020S', {1: 'BUCK_SW', 2: '+5V'},
      side=True)
C(p, 'C4', '10uF 50V', 'VM', 'GND', C1206)
C(p, 'C5', '10uF 50V', 'VM', 'GND', C1206)
C(p, 'C6', '100nF 50V', 'VM', 'GND')
C(p, 'C7', '22uF 10V', '+5V', 'GND', C0805)
C(p, 'C8', '22uF 10V', '+5V', 'GND', C0805)
p.row()
p.add('D2', 'Device:D_Schottky', 'B5819W', SOD123, {1: '+5V_SYS', 2: '+5V'}, rot=90, side=True)
p.add('D3', 'Device:D_Schottky', 'B5819W', SOD123, {1: '+5V_SYS', 2: 'VBUS'}, rot=90, side=True)
p.add('U3', 'Regulator_Linear:AP2112K-3.3', 'AP2112K-3.3', 'Package_TO_SOT_SMD:SOT-23-5',
      {1: '+5V_SYS', 2: 'GND', 3: '+5V_SYS', 4: 'NC', 5: '+3V3'})
C(p, 'C9', '1uF', '+5V_SYS', 'GND')
C(p, 'C10', '4.7uF', '+3V3', 'GND')
TPT(p, 'TP1', 'VM')
TPT(p, 'TP2', '+5V')
TPT(p, 'TP3', '+3V3')
TPT(p, 'TP4', 'GND')
p.row()
for n in ('VM', '+5V', '+5V_SYS', 'GND'):
    p.flag(n)
p.notes('J1/J2: 1 VM, 2 GND, 3 CANH, 4 CANL, wired in parallel: bus VM passes straight through.\n'
        'F1 protects this node only. Q1 = reverse-polarity P-FET (drain at the input), D4 clamps VGS.\n'
        'D1 SMBJ15A: 12 V systems. TMC2209 operating max 29 V, abs max 32 V (see design-notes).\n'
        'VM_SENSE = VM / 11 -> PA0 (ADC watchdog for brown-out save).\n'
        'D2/D3: USB alone powers MCU + encoder; driver and CAN stay off without VM.')

# ---------------- mcu ----------------
m = Sheet('mcu', 3, 'MCU: STM32G0B1CBT6, clock, reset, boot, LEDs, SWD')
sheets.append(m)
U1 = {1: 'ID0', 2: 'ID1', 3: 'NC', 4: '+3V3', 5: '+3V3', 6: '+3V3', 7: 'GND', 8: 'HSE_IN', 9: 'HSE_OUT',
      10: 'NRST', 11: 'VM_SENSE', 12: 'NTC', 13: 'TMC_UART', 14: 'ENC_OUT', 15: 'NC', 16: 'TMC_INDEX',
      17: 'TMC_STEP', 18: 'TMC_DIR', 19: 'TMC_DIAG', 20: 'TMC_EN_N', 21: 'NC', 22: 'NC', 23: 'NC', 24: 'NC',
      25: 'AUX_SCL', 26: 'AUX_SDA', 27: 'NC', 28: 'NC', 29: 'DBG_TX', 30: 'LED_STATUS', 31: 'LED_FAULT',
      32: 'DBG_RX', 33: 'USB_DM', 34: 'USB_DP', 35: 'SWDIO', 36: 'SWCLK', 37: 'NC', 38: 'NC', 39: 'NC',
      40: 'NC', 41: 'NC', 42: 'CAN_S', 43: 'NC', 44: 'ENC_DIR', 45: 'ENC_SCL', 46: 'ENC_SDA', 47: 'CAN_RX',
      48: 'CAN_TX'}
m.add('U1', 'MCU_ST_STM32G0:STM32G0B1CBTx', 'STM32G0B1CBT6', 'Package_QFP:LQFP-48_7x7mm_P0.5mm', U1)
m.column()
C(m, 'C11', '100nF', '+3V3', 'GND')
C(m, 'C12', '4.7uF', '+3V3', 'GND')
C(m, 'C13', '100nF', '+3V3', 'GND')
C(m, 'C14', '1uF', '+3V3', 'GND')
C(m, 'C15', '100nF', '+3V3', 'GND')
m.add('Y1', 'Device:Crystal_GND24', '8MHz CL 12pF', 'Crystal:Crystal_SMD_3225-4Pin_3.2x2.5mm',
      {1: 'HSE_IN', 2: 'GND', 3: 'HSE_OUT', 4: 'GND'})
C(m, 'C16', '18pF', 'HSE_IN', 'GND')
C(m, 'C17', '18pF', 'HSE_OUT', 'GND')
C(m, 'C18', '100nF', 'NRST', 'GND')
m.add('SW1', 'Switch:SW_Push', 'RESET', SW, {1: 'NRST', 2: 'GND'})
m.row()
m.add('SW2', 'Switch:SW_Push', 'BOOT', SW, {1: '+3V3', 2: 'BOOT_SW'})
R(m, 'R4', '1k', 'BOOT_SW', 'SWCLK')
R(m, 'R5', '1k', 'LED_STATUS', 'LED_G')
m.add('D7', 'Device:LED', 'green', LED0603, {1: 'GND', 2: 'LED_G'}, rot=90, side=True)
R(m, 'R6', '1k', 'LED_FAULT', 'LED_R')
m.add('D8', 'Device:LED', 'red', LED0603, {1: 'GND', 2: 'LED_R'}, rot=90, side=True)
m.add('JP2', 'Jumper:SolderJumper_2_Open', 'ID0', JP2, {1: 'ID0', 2: 'GND'})
m.add('JP3', 'Jumper:SolderJumper_2_Open', 'ID1', JP2, {1: 'ID1', 2: 'GND'})
m.add('J6', 'Connector:TC2030', 'SWD TC2030', 'Connector:Tag-Connect_TC2030-IDC-NL_2x03_P1.27mm_Vertical',
      {1: '+3V3', 2: 'SWDIO', 3: 'NRST', 4: 'SWCLK', 5: 'GND', 6: 'NC'})
TPT(m, 'TP5', 'DBG_TX')
TPT(m, 'TP6', 'DBG_RX')
m.notes('Pin choices and alternatives: doc/pinmap.md (checked by tools/check_pins.py).\n'
        'C11/C12 at VDD (pin 6), C13/C14 at VREF+ (pin 5), C15 at VBAT (pin 4).\n'
        'BOOT: PA14 is also SWCLK. The pin only works as BOOT0 once option nBOOT_SEL = 0 (see pinmap).\n'
        'ID jumpers JP2/JP3 open = id from flash.')

# ---------------- usb ----------------
u = Sheet('usb', 4, 'USB-C device port (flashing, console)')
sheets.append(u)
u.add('J4', 'Connector:USB_C_Receptacle_USB2.0_16P', 'USB-C', 'Connector_USB:USB_C_Receptacle_HRO_TYPE-C-31-M-12',
      {'A1': 'GND', 'A12': 'GND', 'B1': 'GND', 'B12': 'GND', 'A4': 'VBUS', 'A9': 'VBUS', 'B4': 'VBUS',
       'B9': 'VBUS', 'A5': 'CC1', 'B5': 'CC2', 'A6': 'USB_DP', 'B6': 'USB_DP', 'A7': 'USB_DM', 'B7': 'USB_DM',
       'A8': 'NC', 'B8': 'NC', 'SH': 'USB_SHIELD'})
R(u, 'R7', '5.1k', 'CC1', 'GND')
R(u, 'R8', '5.1k', 'CC2', 'GND')
u.add('U4', 'Power_Protection:USBLC6-2SC6', 'USBLC6-2SC6', 'Package_TO_SOT_SMD:SOT-23-6',
      {1: 'USB_DP', 6: 'USB_DP', 3: 'USB_DM', 4: 'USB_DM', 2: 'GND', 5: 'VBUS'})
C(u, 'C19', '1uF', 'VBUS', 'GND')
R(u, 'R9', '1M', 'USB_SHIELD', 'GND')
C(u, 'C20', '4.7nF 100V', 'USB_SHIELD', 'GND')
u.row()
u.flag('VBUS')
u.notes('Device only: separate 5.1k on CC1 and CC2. No series resistors: the G0B1 PHY has them\n'
        'and the D+ pull-up built in. VBUS only ever flows into the board (D3 on the power sheet).')

# ---------------- can ----------------
c = Sheet('can', 5, 'CAN transceiver and termination')
sheets.append(c)
c.add('U5', 'Interface_CAN_LIN:TJA1051T-3', 'TJA1051T/3', 'Package_SO:SOIC-8_3.9x4.9mm_P1.27mm',
      {1: 'CAN_TX', 2: 'GND', 3: '+5V', 4: 'CAN_RX', 5: '+3V3', 6: 'CANL', 7: 'CANH', 8: 'CAN_S'})
R(c, 'R10', '10k', '+3V3', 'CAN_S')
C(c, 'C21', '100nF', '+5V', 'GND')
C(c, 'C22', '4.7uF', '+5V', 'GND')
C(c, 'C23', '100nF', '+3V3', 'GND')
c.row()
R(c, 'R11', '62R 1%', 'CANH', 'TERM_H', R1206)
R(c, 'R12', '62R 1%', 'CANL', 'TERM_L', R1206)
c.add('JP1', 'Jumper:SolderJumper_3_Bridged123', 'TERM (closed)', JP3, {1: 'TERM_H', 2: 'TERM_MID', 3: 'TERM_L'})
C(c, 'C24', '4.7nF', 'TERM_MID', 'GND')
c.add('D5', 'Power_Protection:SP0502BAHT', 'PESD2CAN', 'Package_TO_SOT_SMD:SOT-23',
      {1: 'CANH', 2: 'CANL', 3: 'GND'})
c.notes('S (pin 8) high = silent: R10 keeps the transceiver passive until firmware drives PB3 low.\n'
        'Split termination 2 x 62R + 4.7nF, JP1 closed by default. Cut both bridges on mid-chain nodes.\n'
        'D5: 24 V working voltage, covers a 12 V VM short onto a CAN wire.')

# ---------------- driver ----------------
d = Sheet('driver', 6, 'Stepper driver TMC2209 and motor connector')
sheets.append(d)
d.add('U6', 'Driver_Motor:TMC2209-LA', 'TMC2209-LA', 'Package_DFN_QFN:VQFN-28-1EP_5x5mm_P0.5mm_EP3.7x3.7mm_ThermalVias',
      {1: 'MOT_B2', 2: 'TMC_EN_N', 3: 'GND', 4: 'TMC_CPO', 5: 'TMC_CPI', 6: 'TMC_VCP', 7: 'GND', 8: 'TMC_5V',
       9: 'GND', 10: 'GND', 11: 'TMC_DIAG', 12: 'TMC_INDEX', 13: 'GND', 14: 'TMC_PDN', 15: '+3V3',
       16: 'TMC_STEP', 17: 'TMC_VREF', 18: 'GND', 19: 'TMC_DIR', 20: 'GND', 21: 'MOT_A2', 22: 'VM',
       23: 'TMC_BRA', 24: 'MOT_A1', 25: 'NC', 26: 'MOT_B1', 27: 'TMC_BRB', 28: 'VM', 29: 'GND'})
d.column()
C(d, 'C25', '22nF 50V', 'TMC_CPO', 'TMC_CPI')
C(d, 'C26', '100nF 50V', 'TMC_VCP', 'VM')
C(d, 'C27', '2.2uF', 'TMC_5V', 'GND')
C(d, 'C28', '100nF', 'TMC_5V', 'GND')
C(d, 'C29', '100nF', '+3V3', 'GND')
C(d, 'C30', '100nF 50V', 'VM', 'GND')
C(d, 'C31', '100nF 50V', 'VM', 'GND')
R(d, 'R13', '0.11R 1%', 'TMC_BRA', 'GND', R1206)
R(d, 'R14', '0.11R 1%', 'TMC_BRB', 'GND', R1206)
d.row()
R(d, 'R15', '0R', 'TMC_VREF', 'GND')
R(d, 'R16', '10k', '+3V3', 'TMC_VREF', dnp=True)
R(d, 'R17', '1k', 'TMC_UART', 'TMC_PDN')
R(d, 'R18', '10k', '+3V3', 'TMC_UART')
R(d, 'R19', '10k', '+3V3', 'TMC_EN_N')
d.add('J3', 'Connector_Generic:Conn_01x04', 'MOTOR JST-XH', 'Connector_JST:JST_XH_S4B-XH-SM4-TB_1x04-1MP_P2.50mm_Horizontal',
      {1: 'MOT_A1', 2: 'MOT_A2', 3: 'MOT_B1', 4: 'MOT_B2'})
d.add('TH1', 'Device:Thermistor_NTC', '10k B3950', 'Resistor_SMD:R_0603_1608Metric', {1: 'NTC', 2: 'GND'}, side=True)
R(d, 'R20', '10k 1%', '+3V3', 'NTC')
C(d, 'C32', '100nF', 'NTC', 'GND')
d.notes('Safe boot: R19 holds ENN high (bridge off); R15 holds VREF at 0 V (I_scale_analog = 1 at reset).\n'
        'Firmware sets I_scale_analog = 0 (internal reference) over UART, then enables the bridge.\n'
        'UART: USART2 half-duplex on PA2, 1k series (datasheet Fig. 4.1), address 0 (MS1 = MS2 = GND).\n'
        'R16 (DNP) + R15 removed = analog VREF for standalone use. TH1 sits next to the exposed pad.')

# ---------------- encoder ----------------
e = Sheet('encoder', 7, 'Magnetic encoder AS5600')
sheets.append(e)
e.add('U7', 'motor-node:AS5600', 'AS5600-ASOM', 'Package_SO:SOIC-8_3.9x4.9mm_P1.27mm',
      {1: '+3V3', 2: '+3V3', 3: 'ENC_OUT', 4: 'GND', 5: 'NC', 6: 'ENC_SDA', 7: 'ENC_SCL', 8: 'ENC_DIR'})
C(e, 'C33', '100nF', '+3V3', 'GND')
C(e, 'C34', '1uF', '+3V3', 'GND')
R(e, 'R21', '2.2k', '+3V3', 'ENC_SDA')
R(e, 'R22', '2.2k', '+3V3', 'ENC_SCL')
R(e, 'R23', '10k', 'ENC_DIR', 'GND')
e.notes('3.3 V mode: VDD5V and VDD3V3 tied together. I2C1 at 1 MHz Fast-mode Plus, 2.2k pull-ups.\n'
        'U7 centred on the motor shaft, magnet 0.5-3 mm above the package. PGO open (internal pull-up).')

# ---------------- aux ----------------
a = Sheet('aux', 8, 'AUX connector (Qwiic pinout: I2C2 or two GPIOs)')
sheets.append(a)
a.add('J5', 'Connector_Generic:Conn_01x04', 'AUX JST-SH (Qwiic)', 'Connector_JST:JST_SH_SM04B-SRSS-TB_1x04-1MP_P1.00mm_Horizontal',
      {1: 'GND', 2: '+3V3', 3: 'AUX_SDA_C', 4: 'AUX_SCL_C'})
R(a, 'R24', '100R', 'AUX_SDA_C', 'AUX_SDA')
R(a, 'R25', '100R', 'AUX_SCL_C', 'AUX_SCL')
R(a, 'R26', '4.7k', '+3V3', 'AUX_SDA')
R(a, 'R27', '4.7k', '+3V3', 'AUX_SCL')
C(a, 'C35', '1nF', 'AUX_SDA', 'GND', dnp=True)
C(a, 'C36', '1nF', 'AUX_SCL', 'GND', dnp=True)
a.add('D6', 'Power_Protection:SP0502BAHT', 'PESD3V3L2BT', 'Package_TO_SOT_SMD:SOT-23',
      {1: 'AUX_SDA_C', 2: 'AUX_SCL_C', 3: 'GND'})
a.notes('Fit C35/C36 (4.7k x 1nF = 4.7 us) when the pins are used as switch inputs, not for I2C.\n'
        '+3V3 out: keep the load <= 100 mA.')

# ---------------- root ----------------
root = Sch(NAME, LIBS, paper='A4')
root.title = ['title_block', ['title', Q('Motor node - CAN closed-loop stepper node')], ['date', Q(DATE)],
              ['rev', Q(REV)], ['company', Q('motor-node')],
              ['comment', '1', Q('STM32G0B1 + TMC2209 + AS5600 + TJA1051T/3 + USB-C, 42.3 x 42.3 mm, 4 layers')]]
root.text('MOTOR NODE', 12.7, 12.7, size=3, bold=True)
root.text('Bus: VM + GND + CANH + CANL on two Micro-Fit 2x2 (in / out). See doc/pinmap.md and doc/design-notes.md.',
          12.7, 20.32)
for i, sh in enumerate(sheets):
    add_sheet(root, sh.s, 20.32 + (i % 4) * 66.04, 40.64 + (i // 4) * 30.48, w=50.8, h=15.24)


def main():
    # nets used on more than one sheet become global labels
    where = {}
    for sh in sheets:
        for n in sh.s.labels:
            where.setdefault(n, set()).add(sh.s.name)
    glob = {n for n, w in where.items() if len(w) > 1}
    intent = {}
    for sh in sheets:
        open(f'{PRJ}/{sh.s.name}.kicad_sch', 'w').write(sh.s.render(glob))
        for k, v in sh.s.intent.items():
            assert k not in intent, f'duplicate ref {k}'
            intent[k] = v
    out = f'{PRJ}/{NAME}.kicad_sch'
    open(out, 'w').write(root.render())
    print('global nets:', ' '.join(sorted(glob)))
    with tempfile.TemporaryDirectory() as t:
        net = f'{t}/n.net'
        r = subprocess.run(['kicad-cli', 'sch', 'export', 'netlist', '--format', 'kicadsexpr', '-o', net, out],
                           capture_output=True, text=True)
        if r.returncode:
            print(r.stdout[-500:], r.stderr[-800:])
            return 1
        return 1 if check_netlist(net, intent) else 0


if __name__ == '__main__':
    sys.exit(main())

# Source-side limit of the LIC (CDA LIC1840Q3R8757) for heater power.
# Inputs (source: CDA LIC datasheets via research tool, 2025-08-22 CN spec and ersa EN spec):
#   ESR AC 1 kHz 60 mOhm; DC internal resistance 160 mOhm (CN spec 2025); measured 33.9 mOhm @25C/600 mA (EN spec table)
#   rated (continuous, +15C) current 3.0 A, peak 30 A, min voltage 2.5 V
# Model: LIC = ideal source Voc in series with R; converter input power P_in = I*(Voc - I*R); output = eta*P_in, eta = 0.90 (ASSUMPTION)
# Firmware cap: IBAT_LIM 10 A in OTG (sc_SetMode @0xed0c, value 10f from fe5c/1b3e8) -> real setting (SET+1)*30/256
import math
eta = 0.90
def ibat_real(i, ratio=6):
    s = int(i * 256 / (ratio * 5) - 1)
    return (s + 1) * ratio * 5 / 256, s
for i in (10.0, 3.1322, 3.0):
    print('IBAT request %.4f A -> SET=%d -> %.3f A' % (i, ibat_real(i)[1], ibat_real(i)[0]))
print()
print('Voc_V  R_mOhm  Pmax_in_W(V^2/4R)  out@IBAT10A_W  I_for_30Wout_A(Vterm)  I_for_60Wout_A(Vterm)')
for voc in (4.1, 3.8, 3.4, 3.0, 2.7):
    for r in (0.034, 0.060, 0.160):
        pmax = voc * voc / (4 * r)
        i10 = ibat_real(10.0)[0]
        p10 = eta * i10 * (voc - i10 * r) if voc - i10 * r > 0 else 0
        cols = []
        for pout in (30, 60):
            pin = pout / eta
            d = voc * voc - 4 * r * pin
            if d < 0:
                cols.append('impossible')
            else:
                i = (voc - math.sqrt(d)) / (2 * r)
                cols.append('%.1f (%.2f V)' % (i, voc - i * r))
        print('%4.1f  %6.0f  %17.1f  %13.1f  %21s  %21s' % (voc, r * 1000, pmax, p10, cols[0], cols[1]))
print()
for p in (30, 45, 60):
    print('full-on %d W out from 4.1->2.612 V (3745 J, eta 0.9): %.0f s' % (p, 3745 * eta / p))
for pin in (5 * 0.5, 5 * 0.9, 5 * 1.5, 5 * 2.0, 5 * 3.0):
    print('charge from 5 V at %.1f W in (eta 0.9), 2.612->4.1 V: %.1f min' % (pin, 3745 / (pin * eta) / 60))

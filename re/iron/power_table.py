# Heater power bounds from firmware constants (see REPORT.md sec. 4):
#   VBUS set by sc_SetMode/sc_Init: 12.0 V (0xec98, 0x10f3c) / 12.5 V (0xfe5c); IBUS_LIM 5 A, IBAT_LIM 10 A (OTG mode)
#   max pulse 4000 ticks * 50 us = 200 ms, then 5 ms + 4 x 10 ms off (heat_Task 0x1a9d0) -> duty_max = 200/245
#   tip window 3.00..7.00 Ohm (0x1a9d0: 300 < R*100 < 700), filter seed 7200/16 = 4.50 Ohm (SRAM init 0x20000340)
# ASSUMPTION (not from code): heater sits directly on SC8815 VBUS; converter efficiency eta = 0.90.
duty = 200 / 245
eta = 0.90
print('VBUS_V  R_ohm  P_peak_W  P_avg_max_W  I_bus_A  I_bat_A@4.1V  I_bat_A@3.0V  I_bat_A@2.612V')
for v in (12.0, 12.5):
    for r in (3.0, 4.0, 4.5, 7.0):
        p = v * v / r
        print('%5.1f  %5.2f  %8.1f  %11.1f  %7.2f  %12.1f  %12.1f  %14.1f' % (
            v, r, p, p * duty, v / r, p / eta / 4.1, p / eta / 3.0, p / eta / 2.612))
print('duty_max = %.3f' % duty)
print('IBAT_LIM 10 A at eta=0.9 caps output power at: 4.1V %.1f W, 3.0V %.1f W, 2.612V %.1f W' % (10*4.1*eta, 10*3.0*eta, 10*2.612*eta))
print('LIC energy 4.1V->2.612V: %.0f J (%.2f Wh);  3.8V->2.612V: %.0f J' % (0.5*750*(4.1**2-2.612**2), 0.5*750*(4.1**2-2.612**2)/3600, 0.5*750*(3.8**2-2.612**2)))
print('VBUS needed for 60 W: R=4.0 %.1f V, R=4.5 %.1f V' % ((60*4.0)**0.5, (60*4.5)**0.5))

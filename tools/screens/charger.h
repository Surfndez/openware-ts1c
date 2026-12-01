/*
 * The station's USB PD as its PD page shows it in make screens (harness.c) and in the emulator (tools/emulator/proto.c):
 * the owner's charger, a 12 V 3 A contract out of 5, 9, 12, 15 V 3 A, 20 V 3.25 A and two PPS. make screens leaves the
 * home screens without a contract (pd_contract_mv() 0, the bench's USB port); the emulator's station runs on this one,
 * its dock at 12 V with the budget.
 */

#ifndef SCREENS_CHARGER_H
#define SCREENS_CHARGER_H

#include "pd.h"

/* Source PDOs as the caps carry them. */
#define FIXED(mv, ma)           ((uint32_t)(mv) / 50u << 10 | (uint32_t)(ma) / 10u)
#define PPS(min_mv, max_mv, ma) (3u << 30 | (uint32_t)(max_mv) / 100u << 17 | (uint32_t)(min_mv) / 100u << 8 | (uint32_t)(ma) / 50u)

static const struct pd_status charger = {
    .state = PD_ST_READY, .cc = 2, .bc_lvl = 3, .rev = 3, .pdo_count = 7,
    .pdo = { FIXED(5000, 3000), FIXED(9000, 3000), FIXED(12000, 3000), FIXED(15000, 3000), FIXED(20000, 3250),
             PPS(3300, 11000, 3000), PPS(3300, 21000, 3000) },
    .req_pos = 3, .req_mv = 12000, .req_ma = 3000, .contract_mv = 12000, .contract_ma = 3000, .budget_ma = 2800,
    .longest_us = 187,
};

#endif

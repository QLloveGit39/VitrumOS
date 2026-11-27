#pragma once
#include <stdint.h>

/* Mark [base, base+size) as write-combining in the MTRRs.
 * Returns 1 on success (or if it was already fine), 0 if it could not be set.
 * Call before touching the framebuffer. */
int mtrr_set_wc(uint32_t base, uint32_t size);

/* Diagnostics: total variable ranges and the cache type of a range
 * (-1 = not covered by any variable range). */
int mtrr_var_count(void);
int mtrr_type_of(uint32_t addr);

/* Result of the last mtrr_set_wc(): 1 = WC active, 0 = failed, -1 = not tried */
extern int mtrr_wc_state;

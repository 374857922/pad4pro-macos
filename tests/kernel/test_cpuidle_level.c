/* SPDX-License-Identifier: APSL-2.0 */
/* piano_pm_level_off: only INVALID_PARAMETERS turns a cpuidle level off; success (a quick return included), DENIED and the other
 * PSCI errors keep it. */
#include <assert.h>
#include <stdio.h>

#include "piano_pm_policy.h"

int
main(void)
{
	assert(piano_pm_level_off(-2));
	assert(!piano_pm_level_off(0));    /* suspended, or back at once for a pending wakeup */
	assert(!piano_pm_level_off(-3));   /* DENIED */
	assert(!piano_pm_level_off(-1));   /* NOT_SUPPORTED */
	assert(!piano_pm_level_off(-9));   /* INVALID_ADDRESS */
	printf("kernel-cpuidle-level: all tests passed\n");
	return 0;
}

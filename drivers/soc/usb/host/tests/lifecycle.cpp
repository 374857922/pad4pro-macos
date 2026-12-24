// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "ControllerLoan.h"
#include <cassert>
using namespace sm8750usbhost;
int main() {
    ControllerLoan c;
    assert(c.begin()); c.started();
    assert(c.end(true, true) == LoanEnd::none);
    assert(c.end(false, true) == LoanEnd::unplug);
    assert(c.returning() && !c.returning()); c.returned(true);
    assert(!c.begin()); c.disconnected();
    assert(c.begin()); c.started();
    assert(c.end(true, false) == LoanEnd::role);
    assert(c.returning()); c.returned(true);
    assert(c.begin()); c.started();   // a role swap that returned cleanly allows another loan on the same connection
    assert(c.end(true, false) == LoanEnd::role);
    assert(c.returning()); c.returned(false);   // no gadget: this connection gets no other loan, the next one does
    assert(!c.begin());
    c.disconnected(); assert(c.begin());
}

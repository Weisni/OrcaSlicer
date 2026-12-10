#pragma once

namespace Slic3r::HaPrintReservation {
template<class Refresh, class Release>
void release_before_dispatch(Refresh &&refresh, Release &&release)
{
    // A cancelled read can leave a committed reservation's receipt pending.
    // Reconcile it before the inverse operation, and verify the resulting state.
    refresh();
    release();
    refresh();
}
}

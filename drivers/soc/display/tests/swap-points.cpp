// SPDX-License-Identifier: BSD-2-Clause-Patent
// What a frame waits for of the GPU, from its swap_submit to its copy (GopCompose.h SwapPoints, mergeJobs).
#include <cassert>
#include <cstdio>
#include "GopCompose.h"

int main()
{
  gopcompose::SwapPoints points;
  GpuSwap out{};
  // The next frame announced its work before this one was programmed: each takes what was true when it was submitted, once.
  points.record(1304104, {9, 100});
  points.record(1304106, {10, 140});
  assert(points.take(1304104, &out) && out.ticket == 9 && out.value == 100);
  assert(!points.take(1304104, &out));
  assert(points.take(1304106, &out) && out.ticket == 10 && out.value == 140);
  // A swap that failed leaves nothing, and does not touch a newer one in the same place.
  points.record(17, {1, 1});
  points.cancel(17);
  assert(!points.take(17, &out));
  points.record(17, {1, 1});
  points.record(33, {2, 2});
  points.cancel(17);
  assert(!points.take(17, &out) && points.take(33, &out) && out.ticket == 2);
  points.record(0, {3, 3});
  assert(!points.take(0, &out));
  points.record(40, {4, 4});
  points.reset();
  assert(!points.take(40, &out));

  // Frames merged into one job wait for all that any of them needed.
  gopcompose::Slot slot;
  gopcompose::Job displaced, job;
  job.kind = gopcompose::Job::kFull;
  job.gpu = {9, 505};
  assert(gopcompose::offer(slot, job, &displaced) == gopcompose::Offer::Taken);
  job.gpu = {14, 500};
  assert(gopcompose::offer(slot, job, &displaced) == gopcompose::Offer::Merged);
  job.gpu = {4, 0};
  assert(gopcompose::offer(slot, job, &displaced) == gopcompose::Offer::Merged);
  assert(slot.job.gpu.ticket == 14 && slot.job.gpu.value == 505);
  std::printf("display swap-points host tests passed\n");
  return 0;
}

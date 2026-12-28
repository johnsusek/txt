#include "query/query.hpp"

#include <algorithm>
#include <atomic>
#include <exception>
#include <thread>

namespace txt {

// How many threads work at once, how many indexes past the last one taken they may start on, and how many bytes of finished work may wait to be taken.
constexpr size_t workerLimit = 4;
constexpr size_t ahead = 64;
constexpr size_t heldLimit = size_t{64} * 1024 * 1024;

bool runOrdered(size_t count, const std::function<size_t(size_t)>& work, const std::function<bool(size_t)>& take) {
  std::vector<std::atomic<bool>> ready(count);
  std::vector<std::exception_ptr> thrown(count);
  std::vector<size_t> sizes(count);
  std::atomic<size_t> next = 0;
  std::atomic<size_t> taken = 0;
  std::atomic<size_t> held = 0;
  std::atomic<bool> stopped = false;
  std::vector<std::thread> workers;
  std::exception_ptr failure;

  auto labor = [&]() {
    for (size_t index = next++; index < count; index = next++) {
      // Past the byte limit only the index the caller waits for is started, so the run never stalls.
      // held falls only as taken rises, so a wait on taken misses no change.
      for (size_t done = taken; (index >= done + ahead || (index > done && held > heldLimit)) && !stopped; done = taken) {
        taken.wait(done);
      }

      if (stopped) return;

      try {
        sizes[index] = work(index);
      } catch (...) {
        thrown[index] = std::current_exception();
      }

      held += sizes[index];
      ready[index] = true;
      ready[index].notify_one();
    }
  };

  size_t wanted = std::min({count, workerLimit, static_cast<size_t>(std::max(1u, std::thread::hardware_concurrency()))});

  workers.reserve(wanted);

  // A thread that cannot start, for want of memory too, leaves the work to the ones that did. Leaving here with a thread running would end the process,
  // which is why the vector has its room before the first one starts.
  try {
    while (workers.size() < wanted) {
      workers.emplace_back(labor);
    }
  } catch (...) {
    if (workers.empty()) throw;
  }

  // What a work or a take throws is thrown again below, once every thread has ended, so it leaves this call as it would with no threads.
  for (size_t index = 0; index < count && !stopped; index++) {
    ready[index].wait(false);
    failure = thrown[index];

    try {
      stopped = failure || !take(index);
    } catch (...) {
      failure = std::current_exception();
      stopped = true;
    }

    held -= sizes[index];
    taken = index + 1;
    taken.notify_all();
  }

  for (std::thread& worker : workers) {
    worker.join();
  }

  if (failure) std::rethrow_exception(failure);

  return !stopped;
}

}

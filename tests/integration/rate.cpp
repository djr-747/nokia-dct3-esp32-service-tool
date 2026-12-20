// Explicit, read-only measurement on a handset with a known reference.
// Each range is received again, including on repeated timings. No emulated
// data, cached pages, host-side file streaming or firmware writes.
#include "link.hpp"
#include <iostream>
#include <iomanip>
using namespace dct3;
int main(int argc, char** argv) {
  try {
    require(argc >= 8 && !(argc % 2),
            "test-rate PORT MODEL REFERENCE START_HEX PAGES HALF_US GAP_US [HALF_US GAP_US ...]");
    Request r;
    r.model = &modelOf(argv[2]);
    r.port = argv[1];
    r.lcd = true;
    require(!emulatorPort(r.port), "Use a physical port");
    const auto reference = readFile(argv[3], r.model->size());
    auto a = number(argv[4], 16), pages = number(argv[5]);
    require(a >= Base && a < r.model->end() && a % Page == 0 && pages &&
                pages <= (r.model->end() - a) / Page,
            "Bad range");
    auto expected = View(reference).subspan(a - Base, Page * pages);
    Observer obs;
    obs.log = [](const auto& msg) { std::cout << now() << " " << msg << std::endl; };
    auto port = openPort(r.port);
    Session session(*port, r, obs);
    // One untimed, known page includes all startup and loader overhead.
    session.request.readTiming = Request::Timing{10, 10, 20};
    auto first = session.capture(a, a + Page);
    identical(expected.first(Page), first, a);
    for (int i = 6; i < argc; i += 2) {
      auto half = number(argv[i]), gap = number(argv[i + 1]);
      session.request.readTiming = Request::Timing{half, half, gap};
      std::cout << now() << "  " << half << "/" << gap << " us  " << hex(a) << "  " << pages
                << " pages  " << std::flush;
      auto start = std::chrono::steady_clock::now();
      auto bytes = session.capture(a, a + pages * Page);
      double seconds =
          std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
      identical(expected, bytes, a);
      std::cout << std::fixed << std::setprecision(3) << seconds << " s  " << 4.0 * pages / seconds
                << " KiB/s  matched " << hash(bytes) << std::endl;
    }
    session.finish();
    std::cout << session.status() << std::endl;
  } catch (const std::exception& e) {
    std::cerr << "Stopped " << e.what() << "\n";
    return 1;
  }
}

"""Run with python3 test/test_queued_page_turns.py (requires a host C++ compiler)."""

from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
source = (ROOT / "src/activities/reader/EpubReaderActivity.cpp").read_text()

# Extract the production queue methods, which sit together after loop().
start = "void EpubReaderActivity::queueManualTurn("
end = "void EpubReaderActivity::jumpToPercent("
queue = start + source.split(start, 1)[1].split(end, 1)[0]
queue = queue.replace("EpubReaderActivity::", "Reader::")

harness = r"""
#include <atomic>
#include <cassert>
#include <cstdint>

struct Reader {
  static constexpr int8_t MAX_QUEUED_TURNS = 5;
  int8_t pendingManualTurn = 0;
  std::atomic<bool> quickPageRequested{false};
  bool quickPageShown = false;
  int page = 10, updates = 0;
  bool pageTurn(bool forward) {
    if (!forward && page == 0) return false;
    page += forward ? 1 : -1;
    return true;
  }
  void requestUpdate() { ++updates; }
  void queueManualTurn(bool forward);
  bool turnFromQueue(bool& forward);
  bool clearQueuedTurns();
  // The render task takes the request when it starts drawing.
  bool render() { return quickPageRequested.exchange(false); }
  bool drainOne() {
    if (pendingManualTurn == 0) return false;
    bool forward = true;
    turnFromQueue(forward);
    return true;
  }
};

@QUEUE@

int main() {
  // Three presses during a render: two quick pages, then a full one.
  {
    Reader r;
    for (int i = 0; i < 3; ++i) r.queueManualTurn(true);
    assert(r.pendingManualTurn == 3);
    assert(r.drainOne() && r.render() && r.page == 11);
    assert(r.drainOne() && r.render() && r.page == 12);
    assert(r.drainOne() && !r.render() && r.page == 13);
    assert(!r.drainOne() && r.updates == 0);
  }
  // The queue is bounded.
  {
    Reader r;
    for (int i = 0; i < 9; ++i) r.queueManualTurn(false);
    assert(r.pendingManualTurn == -Reader::MAX_QUEUED_TURNS);
  }
  // An opposite press cancels one turn; no redraw while nothing quick is shown.
  {
    Reader r;
    r.queueManualTurn(true);
    r.queueManualTurn(true);
    r.queueManualTurn(false);
    assert(r.pendingManualTurn == 1 && r.updates == 0);
  }
  // Cancelling after the quick page was drawn redraws it in full.
  {
    Reader r;
    r.queueManualTurn(true);
    r.queueManualTurn(true);
    assert(r.drainOne() && r.render());
    r.queueManualTurn(false);
    assert(r.pendingManualTurn == 0 && r.updates == 1 && !r.quickPageShown);
    assert(!r.render());
  }
  // Cancelling before the render took the request needs no extra redraw.
  {
    Reader r;
    r.queueManualTurn(true);
    r.queueManualTurn(true);
    assert(r.drainOne());
    r.queueManualTurn(false);
    assert(r.updates == 0 && !r.render());
  }
  // A failed turn clears the queue and draws the page in full.
  {
    Reader r;
    r.page = 0;
    r.queueManualTurn(false);
    r.queueManualTurn(false);
    assert(r.drainOne() && r.pendingManualTurn == 0 && !r.render());
  }
  // Clearing the queue under a drawn quick page asks for a full redraw.
  {
    Reader r;
    r.queueManualTurn(true);
    r.queueManualTurn(true);
    assert(r.drainOne() && r.render());
    assert(r.clearQueuedTurns() && r.pendingManualTurn == 0 && !r.quickPageShown);
    assert(!r.clearQueuedTurns());
  }
  // Clearing before the render took the request makes that render a full one.
  {
    Reader r;
    r.queueManualTurn(true);
    r.queueManualTurn(true);
    assert(r.drainOne());
    assert(!r.clearQueuedTurns() && !r.render());
  }
}
"""
harness = harness.replace("@QUEUE@", queue)
with tempfile.TemporaryDirectory() as directory:
    directory = Path(directory)
    cpp = directory / "queued_page_turns.cpp"
    executable = directory / "queued_page_turns"
    cpp.write_text(harness)
    subprocess.run(["c++", "-std=c++20", str(cpp), "-o", str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
print("Queued page turn checks passed")

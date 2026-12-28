#include "edit/edit.hpp"

#include <algorithm>
#include <ostream>

namespace txt {

// A seam is the 2 lines before an edit's lines, the lines it wrote and the 2 after them. Of more than 4 written lines it prints the first 2 and the last 2,
// with "..." between. Seams that overlap pick up where the one before stopped, so no line prints twice.
size_t printSeams(const Document& document, Record& record, std::span<const Written> written, size_t& budget, std::ostream& output) {
  size_t count = document.lines.size();
  size_t last = 0;
  size_t hidden = 0;

  for (const Written& edit : written) {
    size_t from = edit.start > 2 ? edit.start - 2 : 1;
    std::vector<Range> pieces = {{from, edit.start + edit.count + 1}};

    if (edit.count > 4) pieces = {{from, edit.start + 1}, {edit.start + edit.count - 2, edit.start + edit.count + 1}};

    bool complete = true;

    for (size_t piece = 0; piece < pieces.size() && complete; piece++) {
      size_t first = std::max(pieces[piece].first, last + 1);
      size_t end = std::min(pieces[piece].second, count);

      if (piece > 0 && first <= end && first > last + 1) output << "...\n";

      for (size_t number = first; number <= end; number++) {
        if (budget == 0) {
          complete = false;
          break;
        }

        printLine(output, document, number, record);
        budget--;
        last = number;
      }
    }

    if (!complete) hidden++;
  }

  return hidden;
}

}

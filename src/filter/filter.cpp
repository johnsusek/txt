#include "filter/filter.hpp"
#include "spec/spec.hpp"

#include <cctype>
#include <iostream>
#include <limits>
#include <regex>

constexpr size_t gap = std::numeric_limits<size_t>::max();

enum class Action { keep, drop, around, head, tail };

struct Step {
  Action action;
  std::regex pattern;
  size_t count = 0;
};

static bool parseProgram(const std::string& program, std::vector<Step>& steps, std::string& error) {
  size_t position = 0;
  auto skip = [&]() {
    while (position < program.size() && program[position] == ' ') {
      position++;
    }
  };

  while (true) {
    skip();
    size_t start = position;

    while (position < program.size() && std::islower(static_cast<unsigned char>(program[position]))) {
      position++;
    }

    std::string word = program.substr(start, position - start);
    Step step;

    if (word == "keep") {
      step.action = Action::keep;
    } else if (word == "drop") {
      step.action = Action::drop;
    } else if (word == "around") {
      step.action = Action::around;
    } else if (word == "head") {
      step.action = Action::head;
    } else if (word == "tail") {
      step.action = Action::tail;
    } else {
      error = "unknown filter step \"" + program.substr(start, program.find(';', start) - start) + "\"; steps are keep /RE/, drop /RE/, around /RE/ N, head N, tail N";
      return false;
    }

    skip();

    if (step.action == Action::keep || step.action == Action::drop || step.action == Action::around) {
      if (position == program.size() || program[position] != '/') {
        error = word + " needs /RE/";
        return false;
      }

      // The regex runs to the next / that has no backslash before it, and \/ stands for a slash.
      std::string text;

      for (position++; position < program.size() && program[position] != '/'; position++) {
        if (program.compare(position, 2, "\\/") == 0) position++;

        text += program[position];
      }

      if (position == program.size()) {
        error = word + " /RE/ lacks its closing /";
        return false;
      }

      position++;

      if (!compile(text, step.pattern, error)) {
        error = word + " " + error;
        return false;
      }

      skip();
    }

    if (step.action == Action::around || step.action == Action::head || step.action == Action::tail) {
      size_t digits = position;

      while (digits < program.size() && std::isdigit(static_cast<unsigned char>(program[digits]))) {
        digits++;
      }

      if (digits == position || digits - position > 9) {
        error = word + " needs a number";
        return false;
      }

      step.count = std::stoul(program.substr(position, digits - position));
      position = digits;
      skip();
    }

    steps.push_back(step);

    if (position == program.size()) return true;

    if (program[position] != ';') {
      error = "expected ; after " + word;
      return false;
    }

    position++;
  }
}

// Each step maps the list of input line indices it is given to a new one. A gap marks lines left out between two kept by around.
static std::vector<size_t> runStep(const Step& step, const std::vector<std::string>& lines, const std::vector<size_t>& kept) {
  std::vector<size_t> result;

  if (step.action == Action::keep || step.action == Action::drop) {
    for (size_t index : kept) {
      if (index == gap || std::regex_search(lines[index], step.pattern) == (step.action == Action::keep)) result.push_back(index);
    }

    return result;
  }

  if (step.action == Action::around) {
    std::vector<bool> chosen(kept.size(), false);

    for (size_t position = 0; position < kept.size(); position++) {
      if (kept[position] == gap || !std::regex_search(lines[kept[position]], step.pattern)) continue;

      size_t first = position > step.count ? position - step.count : 0;
      size_t last = std::min(position + step.count, kept.size() - 1);

      for (size_t other = first; other <= last; other++) {
        chosen[other] = true;
      }
    }

    for (size_t position = 0; position < kept.size(); position++) {
      if (chosen[position]) {
        result.push_back(kept[position]);
      } else if (!result.empty() && result.back() != gap) {
        result.push_back(gap);
      }
    }

    return result;
  }

  size_t real = 0;

  for (size_t index : kept) {
    real += index != gap;
  }

  // head and tail count only real lines; a gap between two of the lines they keep stays.
  size_t skipped = step.action == Action::tail && real > step.count ? real - step.count : 0;
  size_t seen = 0;

  for (size_t index : kept) {
    if (index != gap) seen++;

    bool inside = step.action == Action::head ? seen <= step.count : seen > skipped;

    if (inside) result.push_back(index);
  }

  return result;
}

bool runFilter(const std::string& program, std::istream& input, std::string& error) {
  std::vector<Step> steps;

  if (!parseProgram(program, steps, error)) return false;

  std::vector<std::string> lines;
  std::string line;

  while (std::getline(input, line)) {
    lines.push_back(line);
  }

  std::vector<size_t> kept(lines.size());

  for (size_t index = 0; index < lines.size(); index++) {
    kept[index] = index;
  }

  try {
    for (const Step& step : steps) {
      kept = runStep(step, lines, kept);
    }
  } catch (const std::regex_error& failure) {
    error = std::string("filter regex failed: ") + failure.what();
    return false;
  }

  size_t shown = 0;
  bool pending = false;

  for (size_t index : kept) {
    if (index == gap) {
      pending = shown > 0;
      continue;
    }

    if (pending) std::cout << "--\n";

    std::cout << lines[index] << "\n";
    pending = false;
    shown++;
  }

  if (shown < lines.size()) std::cerr << "... " << lines.size() - shown << " of " << lines.size() << " lines cut\n";

  return true;
}

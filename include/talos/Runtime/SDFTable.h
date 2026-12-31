//===- SDFTable.h - The objects that SDF can annotate ----------*- C++ -*-===//
//
// The compiler lists the objects of a design here: the instances with their
// ports, module paths, specparams and timing checks. SDFAnnotator.h finds them
// by name. Calls of $sdf_annotate that run during simulation get the list as
// text: numbers with a space after each, and strings as <size>:<bytes>.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_RUNTIME_SDFTABLE_H
#define TALOS_RUNTIME_SDFTABLE_H

#include <array>
#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace talos::sdf {

struct Table {
  static constexpr uint64_t version = 2;
  static constexpr uint32_t none = UINT32_MAX;

  struct Instance {
    /// The hierarchical name, with generate blocks and indices.
    std::string path;
    std::string type;
    uint64_t unitFs = 0, precisionFs = 0;
    template <typename Visit> void fields(Visit &visit) {
      visit(path, type, unitFs, precisionFs);
    }
  };

  struct Terminal {
    std::string name;
    /// "[3]" or "[7:4]" as RecordPort has it, or empty.
    std::string select;
    template <typename Visit> void fields(Visit &visit) { visit(name, select); }
  };

  /// One input and one output of a module path.
  struct Path {
    uint32_t instance = 0;
    Terminal input, output;
    /// 1 for posedge, 2 for negedge.
    uint32_t edge = 0;
    /// 1 with a condition (PathCondition::sourceText), 2 for ifnone.
    uint32_t condition = 0;
    std::string guard;
    /// Expressions (SDFLabel.h) of the declared delays, and of the two limits
    /// of a PATHPULSE$. Empty if no specparam changes them.
    std::vector<std::string> delays, pulse;
    /// The limits come from a PATHPULSE$ and not from the delays (30.7.1).
    bool ownPulse = false;
    /// The delay mode of the module leaves out path delays.
    bool disabled = false;
    /// The limits that SDF has set at the start (AnnotatedTiming::limits).
    uint32_t limits = 0;
    /// The rules of the runtime for this pair.
    std::vector<uint32_t> registrations;
    template <typename Visit> void fields(Visit &visit) {
      visit(instance, input, output, edge, condition, guard, delays, pulse,
            ownPulse, disabled, limits, registrations);
    }
  };

  struct Specparam {
    uint32_t instance = 0;
    std::string name;
    /// The value now, a value of its type, and the initializer if it names
    /// specparams, as in SDFLabel.h.
    std::string value, type, initializer;
    /// It has a use that can't change during simulation.
    bool fixed = false;
    template <typename Visit> void fields(Visit &visit) {
      visit(instance, name, value, type, initializer, fixed);
    }
  };

  struct Port {
    enum Direction : uint32_t { Input, Output, InOut };
    struct Source {
      uint32_t port = 0;
      /// Nothing else drives the net.
      bool sole = false;
      template <typename Visit> void fields(Visit &visit) { visit(port, sole); }
    };
    uint32_t instance = 0;
    /// The name outside of the module (23.2.2.1).
    std::string name;
    uint32_t direction = Input;
    bool connected = false;
    /// An input of an integral type.
    bool supported = false;
    /// The compiled design can delay this port.
    bool separate = false;
    /// The delay is not 0.
    bool delayed = false;
    /// The ports that can drive this one, and the ports of outer instances
    /// through which its signal comes and that can have a delay too.
    std::vector<Source> sources;
    std::vector<uint32_t> outer;
    /// The connection is an expression or a variable and not a net.
    bool anySource = false;
    uint32_t limits = 0;
    std::vector<uint32_t> registrations;
    template <typename Visit> void fields(Visit &visit) {
      visit(instance, name, direction, connected, supported, separate, delayed,
            sources, outer, anySource, limits, registrations);
    }
  };

  /// A load name, either a net in its owning module or a select of a
  /// port. A net names load ports. A select names their timing rows.
  struct Net {
    /// The packed range that a select indexes. The bounds are 32-bit signed.
    struct Range {
      uint32_t left = 0, right = 0;
      /// The bits of an element.
      uint32_t stride = 1;
      template <typename Visit> void fields(Visit &visit) {
        visit(left, right, stride);
      }
    };
    uint32_t instance, port;
    std::string name;
    /// The first `bits` bits of the port are those of the net at the same
    /// distance from the least significant one, or copies of its sign.
    Range net, load;
    uint32_t bits = 0;
    template <typename Visit> void fields(Visit &visit) {
      visit(instance, port, name, net, load, bits);
    }
  };
  struct Selection {
    uint32_t port;
    std::string select;
    /// The contiguous timing rows of this range, including both ends.
    uint32_t first, last;
    template <typename Visit> void fields(Visit &visit) {
      visit(port, select, first, last);
    }
  };

  /// A record that delays a port; checkLoads looks at its source.
  struct Load {
    uint32_t port = 0;
    /// `none` for a delay from all sources.
    uint32_t source = none;
    /// The file, line and column.
    std::string position;
    template <typename Visit> void fields(Visit &visit) {
      visit(port, source, position);
    }
  };

  /// A call during simulation.
  struct Call {
    uint32_t scope = 0;
    uint32_t corner = 0, sourceCorner = 0;
    std::string factor;
    /// The compiler could read the file.
    bool knownFile = false;
    /// Sorted rows of the loads named by this file in this scope.
    std::vector<uint32_t> ports;
    template <typename Visit> void fields(Visit &visit) {
      visit(scope, corner, sourceCorner, factor, knownFile, ports);
    }
  };

  /// The other two corners of a design with VPI path reads (38.10).
  /// They share instance names, terminals and registrations with the active
  /// corner. Only expressions and initial times may differ.
  struct PathCorner {
    std::vector<std::string> delays, pulse;
    /// Delay, reject and error in fs at a common arity. UINT64_MAX is
    /// an unavailable authored time.
    std::vector<uint64_t> banks;
    template <typename Visit> void fields(Visit &visit) {
      visit(delays, pulse, banks);
    }
  };
  struct Corner {
    uint32_t phase = 0;
    std::vector<PathCorner> paths;
    std::vector<Specparam> specparams;
    std::vector<Call> calls;
    template <typename Visit> void fields(Visit &visit) {
      visit(phase, paths, specparams, calls);
    }
  };

  /// A primitive driving a module output. The code unit identifies its
  /// inertial driver, if the gate already schedules its transitions.
  struct Gate {
    uint32_t instance;
    std::string output;
    bool turnOff;
    uint64_t codeUnit = UINT64_MAX;
    uint64_t rise = 0, fall = 0, off = 0;
    /// Static VPI identity and the authored min:typ:max alternatives in fs.
    uint64_t vpiObject = UINT64_MAX;
    std::vector<uint64_t> corners;
    template <typename Visit> void fields(Visit &visit) {
      visit(instance, output, turnOff, codeUnit, rise, fall, off, vpiObject,
            corners);
    }
  };

  /// A timing check. Only calls at the start change it, so the text of the
  /// table leaves it out.
  struct Check {
    enum class Kind {
      Setup,
      Hold,
      SetupHold,
      Recovery,
      Removal,
      RecRem,
      Skew,
      TimeSkew,
      FullSkew,
      Width,
      Period,
      NoChange,
      Other
    };
    struct Event {
      Terminal terminal;
      /// The transitions 01, 0x, 10, 1x, x0 and x1, a bit for each.
      uint32_t transitions = 0;
      std::string condition;
    };
    uint32_t instance = 0;
    Kind kind = Kind::Other;
    std::vector<Event> events;
    std::string timestamp, timecheck;
    /// The expressions of the limits by argument; empty without a specparam.
    std::array<std::string, 4> limits;
  };

  /// The step of the simulation time.
  uint64_t precisionFs = 0;
  /// The default pulse limits in percent of a path delay (30.7.2).
  uint32_t rejectPercent = 100, errorPercent = 100;
  std::vector<Instance> instances;
  std::vector<Path> paths;
  std::vector<Specparam> specparams;
  std::vector<Port> ports;
  std::vector<Load> loads;
  std::vector<Call> calls;
  std::vector<Check> checks;
  std::vector<Gate> gates;
  std::vector<Corner> corners;
  std::vector<Net> nets;
  std::vector<Selection> selections;

  std::string encode() const {
    Writer writer;
    uint64_t number = version;
    writer(number);
    const_cast<Table *>(this)->fields(writer);
    return std::move(writer.text);
  }

  static std::optional<Table> decode(std::string_view text) {
    Reader reader{text};
    uint64_t number = 0;
    reader(number);
    Table table;
    if (number != version)
      return std::nullopt;
    table.fields(reader);
    if (reader.failed || !reader.text.empty() || !table.isValid())
      return std::nullopt;
    return table;
  }

private:
  template <typename Visit> void fields(Visit &visit) {
    visit(precisionFs, rejectPercent, errorPercent, instances, paths,
          specparams, ports, loads, calls, corners, nets, selections, gates);
  }

  bool isValid() const {
    auto known = [&](uint32_t instance) { return instance < instances.size(); };
    for (const Instance &row : instances)
      if (!row.unitFs || !row.precisionFs || row.unitFs % row.precisionFs)
        return false;
    for (const Path &row : paths)
      if (!known(row.instance) || row.delays.size() > 12 ||
          (!row.pulse.empty() && row.pulse.size() != 2))
        return false;
    for (const Specparam &row : specparams)
      if (!known(row.instance))
        return false;
    for (const Port &row : ports) {
      if (!known(row.instance))
        return false;
      for (const Port::Source &source : row.sources)
        if (source.port >= ports.size())
          return false;
      for (uint32_t outer : row.outer)
        if (outer >= ports.size())
          return false;
    }
    for (const Load &row : loads)
      if (row.port >= ports.size() ||
          (row.source != none && row.source >= ports.size()))
        return false;
    for (const Call &row : calls) {
      if (!known(row.scope) || row.corner > 2 || row.sourceCorner > 2)
        return false;
      for (uint32_t port : row.ports)
        if (port >= ports.size())
          return false;
    }
    for (const Gate &gate : gates)
      if (!known(gate.instance) || gate.rise > INT64_MAX ||
          gate.fall > INT64_MAX || gate.off > INT64_MAX ||
          (!gate.corners.empty() && gate.corners.size() != 9))
        return false;
    for (const Net &net : nets)
      if (!known(net.instance) || net.port >= ports.size() || !net.net.stride ||
          !net.load.stride)
        return false;
    for (const Selection &range : selections)
      if (range.port >= ports.size() || range.first > range.last ||
          range.last >= ports.size())
        return false;
    if (!corners.empty() &&
        (corners.size() != 2 || corners[0].phase == corners[1].phase))
      return false;
    for (const Corner &corner : corners) {
      if (corner.phase > 2 || corner.paths.size() != paths.size() ||
          corner.specparams.size() != specparams.size() ||
          corner.calls.size() != calls.size())
        return false;
      for (const PathCorner &path : corner.paths) {
        size_t n = path.banks.size();
        if ((n != 3 && n != 6 && n != 9 && n != 18 && n != 36) ||
            path.delays.size() > 12 ||
            (!path.pulse.empty() && path.pulse.size() != 2))
          return false;
        for (uint64_t time : path.banks)
          if (time > INT64_MAX && time != UINT64_MAX)
            return false;
      }
      for (const Call &site : corner.calls)
        if (!known(site.scope) || site.corner > 2 || site.sourceCorner > 2)
          return false;
      for (const Specparam &param : corner.specparams)
        if (!known(param.instance))
          return false;
    }
    return rejectPercent <= errorPercent && errorPercent <= 100;
  }

  struct Writer {
    std::string text;

    template <typename... Fields> void operator()(Fields &...fields) {
      (write(fields), ...);
    }
    template <typename Field> void write(Field &field) {
      if constexpr (std::is_integral_v<Field>)
        text += std::to_string(field) + " ";
      else
        field.fields(*this);
    }
    void write(std::string &field) {
      text += std::to_string(field.size()) + ":" + field;
    }
    template <typename Row> void write(std::vector<Row> &rows) {
      text += std::to_string(rows.size()) + " ";
      for (Row &row : rows)
        write(row);
    }
  };

  struct Reader {
    std::string_view text;
    bool failed = false;

    template <typename... Fields> void operator()(Fields &...fields) {
      (read(fields), ...);
    }
    uint64_t number(char end) {
      uint64_t value = 0;
      auto parsed =
          std::from_chars(text.data(), text.data() + text.size(), value);
      auto size = static_cast<size_t>(parsed.ptr - text.data());
      if (parsed.ec != std::errc() || size == text.size() ||
          text[size] != end) {
        failed = true;
        text = {};
        return 0;
      }
      text.remove_prefix(size + 1);
      return value;
    }
    template <typename Field> void read(Field &field) {
      if constexpr (std::is_integral_v<Field>) {
        uint64_t value = number(' ');
        field = static_cast<Field>(value);
        failed |= static_cast<uint64_t>(field) != value;
      } else {
        field.fields(*this);
      }
    }
    void read(std::string &field) {
      uint64_t size = number(':');
      if (size > text.size()) {
        failed = true;
        text = {};
        return;
      }
      field = text.substr(0, size);
      text.remove_prefix(size);
    }
    template <typename Row> void read(std::vector<Row> &rows) {
      uint64_t count = number(' ');
      // Each row has at least one byte.
      if (count > text.size()) {
        failed = true;
        return;
      }
      rows.reserve(count);
      for (; count && !failed; --count)
        read(rows.emplace_back());
    }
  };
};

} // namespace talos::sdf

#endif

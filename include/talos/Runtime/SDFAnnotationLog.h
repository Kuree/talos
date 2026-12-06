//===- SDFAnnotationLog.h - SDF annotation log records -------------------===//

#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace talos::sdf {

struct AnnotationLogField {
  std::string_view name;
  std::size_t index;
  std::string value;
};

// One Talos log line contains an SDF basename, one-based coordinates, the
// record kind and its target. Applied records also include the updated fields.
inline void appendAnnotationLogEntry(
    std::string &output, std::string_view basename, unsigned line,
    unsigned column, std::string_view kind, std::string_view target,
    const std::vector<AnnotationLogField> &fields = {}, bool skipped = false) {
  output.append(basename);
  output.push_back(':');
  output.append(std::to_string(line));
  output.push_back(':');
  output.append(std::to_string(column));
  output.push_back(' ');
  if (skipped)
    output.append("skipped ");
  output.append(kind);
  output.push_back(' ');
  output.append(target);
  for (const AnnotationLogField &field : fields) {
    output.push_back(' ');
    output.append(field.name);
    output.push_back('[');
    output.append(std::to_string(field.index));
    output.append("]=");
    output.append(field.value);
  }
  output.push_back('\n');
}

} // namespace talos::sdf

#include "ros2sa/json_exporter.hpp"
#include "ros2sa/simple_json.hpp"

#include <sstream>

namespace ros2sa {
namespace {
std::string nullable(const std::optional<std::string>& value) { return value ? json::escape(*value) : "null"; }
void location(std::ostringstream& out, const SourceLocation& where) {
  out << "\"file\": " << json::escape(where.file) << ", \"line\": " << where.line;
}
void strings(std::ostringstream& out, const std::vector<std::string>& values) {
  out << '[';
  for (std::size_t i = 0; i < values.size(); ++i) { if (i) out << ", "; out << json::escape(values[i]); }
  out << ']';
}
template <typename T, typename Writer>
void array(std::ostringstream& out, const std::vector<T>& values, Writer writer) {
  out << "[\n";
  for (std::size_t i = 0; i < values.size(); ++i) { out << "    "; writer(values[i]); if (i + 1 != values.size()) out << ','; out << '\n'; }
  out << "  ]";
}
}  // namespace

std::string export_json(const ProjectModel& model) {
  std::ostringstream out;
  out << "{\n  \"nodes\": ";
  array(out, model.nodes, [&](const Node& value) { out << "{\"id\": " << json::escape(value.id) << ", \"name\": " << json::escape(value.name) << ", \"type\": " << json::escape(value.type) << ", "; location(out, value.location); out << '}'; });
  out << ",\n  \"callbacks\": ";
  array(out, model.callbacks, [&](const Callback& value) { out << "{\"id\": " << json::escape(value.id) << ", \"kind\": " << json::escape(value.kind) << ", \"function\": " << nullable(value.function) << ", \"node\": " << nullable(value.node) << ", \"callbackgroup\": " << nullable(value.callbackgroup) << ", "; location(out, value.location); out << '}'; });
  out << ",\n  \"callbackgroups\": ";
  array(out, model.callbackgroups, [&](const CallbackGroup& value) { out << "{\"id\": " << json::escape(value.id) << ", \"type\": " << json::escape(value.type) << ", \"node\": " << nullable(value.node) << ", \"implicit\": " << (value.implicit ? "true" : "false") << ", "; location(out, value.location); out << '}'; });
  out << ",\n  \"executors\": ";
  array(out, model.executors, [&](const Executor& value) { out << "{\"id\": " << json::escape(value.id) << ", \"type\": " << json::escape(value.type) << ", \"nodes\": "; strings(out, value.nodes); out << ", \"callbackgroups\": "; strings(out, value.callbackgroups); out << ", "; location(out, value.location); out << '}'; });
  out << ",\n  \"spins\": ";
  array(out, model.spins, [&](const Spin& value) { out << "{\"id\": " << json::escape(value.id) << ", \"kind\": " << json::escape(value.kind) << ", \"executor\": " << nullable(value.executor) << ", \"node\": " << nullable(value.node) << ", "; location(out, value.location); out << '}'; });
  out << "\n}\n";
  return out.str();
}
}  // namespace ros2sa

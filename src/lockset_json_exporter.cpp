#include "ros2sa/lockset_json_exporter.hpp"

#include "ros2sa/simple_json.hpp"

#include <algorithm>
#include <set>
#include <sstream>
#include <stdexcept>

namespace ros2sa {
namespace {
template <typename T, typename Key>
void sort_by(std::vector<T>& values, Key key) {
  std::sort(values.begin(), values.end(), [&](const T& left, const T& right) {
    return key(left) < key(right);
  });
}

void write_strings(std::ostringstream& out, std::vector<std::string> values) {
  std::sort(values.begin(), values.end());
  values.erase(std::unique(values.begin(), values.end()), values.end());
  out << '[';
  for (std::size_t index = 0; index < values.size(); ++index) {
    if (index) out << ", ";
    out << json::escape(values[index]);
  }
  out << ']';
}

void write_location(std::ostringstream& out, const SourceLocation& value) {
  out << "{\"file\": " << json::escape(value.file)
      << ", \"line\": " << value.line
      << ", \"column\": " << value.column << '}';
}

template <typename T, typename Writer>
void write_array(std::ostringstream& out, const std::vector<T>& values, Writer writer) {
  out << "[\n";
  for (std::size_t index = 0; index < values.size(); ++index) {
    out << "    ";
    writer(values[index]);
    if (index + 1 != values.size()) out << ',';
    out << '\n';
  }
  out << "  ]";
}
}  // namespace

std::vector<std::string> validate_lockset_sidecar(const LocksetSidecar& model) {
  std::vector<std::string> errors;
  std::set<std::string> lock_ids;
  for (const auto& lock : model.locks) {
    if (!lock_ids.insert(lock.id).second)
      errors.push_back("duplicate lock id: " + lock.id);
  }

  std::set<std::string> function_ids;
  std::set<std::string> access_ids;
  for (const auto& function : model.functions) {
    if (!function_ids.insert(function.id).second)
      errors.push_back("duplicate function id: " + function.id);
    for (const auto& access : function.memory_accesses) {
      if (!access_ids.insert(access.id).second)
        errors.push_back("duplicate access id: " + access.id);
      std::set<std::string> context_ids;
      for (const auto& observation : access.observations) {
        if (!context_ids.insert(observation.context_id).second)
          errors.push_back("duplicate context id for access " + access.id + ": " +
                           observation.context_id);
        const std::set<std::string> may(observation.may_lockset.begin(),
                                        observation.may_lockset.end());
        for (const auto& lock : observation.may_lockset)
          if (!lock_ids.count(lock)) errors.push_back("unknown lock in may_lockset: " + lock);
        for (const auto& lock : observation.must_lockset) {
          if (!lock_ids.count(lock)) errors.push_back("unknown lock in must_lockset: " + lock);
          if (!may.count(lock)) errors.push_back("must lock is not in may_lockset: " + lock);
        }
      }
    }
  }

  std::set<std::string> callback_ids;
  for (const auto& binding : model.callback_bindings) {
    if (!callback_ids.insert(binding.callback_id).second)
      errors.push_back("duplicate callback binding: " + binding.callback_id);
    if (!function_ids.count(binding.function_id))
      errors.push_back("unknown function in callback binding: " + binding.function_id);
  }
  return errors;
}

std::string export_lockset_json(const LocksetSidecar& input) {
  const auto errors = validate_lockset_sidecar(input);
  if (!errors.empty()) throw std::invalid_argument(errors.front());

  auto model = input;
  sort_by(model.functions, [](const FunctionRecord& value) { return value.id; });
  sort_by(model.locks, [](const LockRecord& value) { return value.id; });
  sort_by(model.callback_bindings,
          [](const CallbackBinding& value) { return value.callback_id; });
  for (auto& function : model.functions) {
    sort_by(function.memory_accesses,
            [](const MemoryAccessRecord& value) { return value.id; });
    for (auto& access : function.memory_accesses)
      sort_by(access.observations,
              [](const AccessObservation& value) { return value.context_id; });
  }

  std::ostringstream out;
  out << "{\n  \"functions\": ";
  write_array(out, model.functions, [&](const FunctionRecord& function) {
    out << "{\"id\": " << json::escape(function.id)
        << ", \"name\": " << json::escape(function.name)
        << ", \"location\": ";
    write_location(out, function.location);
    out << ", \"memory_accesses\": [";
    for (std::size_t access_index = 0;
         access_index < function.memory_accesses.size(); ++access_index) {
      const auto& access = function.memory_accesses[access_index];
      if (access_index) out << ", ";
      out << "{\"id\": " << json::escape(access.id)
          << ", \"object\": {\"id\": " << json::escape(access.object.id)
          << ", \"name\": " << json::escape(access.object.name)
          << ", \"resolution\": " << json::escape(access.object.resolution)
          << "}, \"kind\": " << json::escape(access.kind)
          << ", \"location\": ";
      write_location(out, access.location);
      out << ", \"observations\": [";
      for (std::size_t observation_index = 0;
           observation_index < access.observations.size(); ++observation_index) {
        const auto& observation = access.observations[observation_index];
        if (observation_index) out << ", ";
        out << "{\"context_id\": " << json::escape(observation.context_id)
            << ", \"may_lockset\": ";
        write_strings(out, observation.may_lockset);
        out << ", \"must_lockset\": ";
        write_strings(out, observation.must_lockset);
        out << ", \"precision\": " << json::escape(observation.precision) << '}';
      }
      out << "]}";
    }
    out << "]}";
  });
  out << ",\n  \"locks\": ";
  write_array(out, model.locks, [&](const LockRecord& lock) {
    out << "{\"id\": " << json::escape(lock.id)
        << ", \"name\": " << json::escape(lock.name)
        << ", \"mode\": " << json::escape(lock.mode)
        << ", \"resolution\": " << json::escape(lock.resolution) << '}';
  });
  out << ",\n  \"callback_bindings\": ";
  write_array(out, model.callback_bindings, [&](const CallbackBinding& binding) {
    out << "{\"callback_id\": " << json::escape(binding.callback_id)
        << ", \"function_id\": " << json::escape(binding.function_id) << '}';
  });
  out << "\n}\n";
  return out.str();
}
}  // namespace ros2sa

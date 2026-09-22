#include "test.hpp"
#include "ros2sa/lockset_json_exporter.hpp"
#include "ros2sa/simple_json.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>

using namespace ros2sa;

namespace {
LocksetSidecar sample_model() {
  LocksetSidecar model;
  model.locks.push_back({"lock_2", "Other::mutex_", "exclusive", "resolved"});
  model.locks.push_back({"lock_1", "MyNode::mutex_", "exclusive", "resolved"});

  MemoryAccessRecord access;
  access.id = "access_1";
  access.object = {"object_1", "MyNode::counter_", "resolved"};
  access.kind = "write";
  access.location = {"src/node.cpp", 42, 7};
  access.observations.push_back({"context_2", {"lock_2"}, {}, "degraded"});
  access.observations.push_back({"context_1", {"lock_1"}, {"lock_1"}, "precise"});

  FunctionRecord function;
  function.id = "function_1";
  function.name = "MyNode::callback";
  function.location = {"src/node.cpp", 40, 1};
  function.memory_accesses.push_back(access);
  model.functions.push_back(function);
  model.callback_bindings.push_back({"callback_1", "function_1"});
  return model;
}
}  // namespace

TEST_CASE("lockset exporter emits exactly three ordered root arrays") {
  const auto text = export_lockset_json(sample_model());
  const auto root = json::parse(text);
  CHECK_EQ(root.object().size(), std::size_t{3});
  CHECK(root.get("functions") != nullptr);
  CHECK(root.get("locks") != nullptr);
  CHECK(root.get("callback_bindings") != nullptr);
  CHECK(text.find("\"functions\"") < text.find("\"locks\""));
  CHECK(text.find("\"locks\"") < text.find("\"callback_bindings\""));
  CHECK(text.find("lock_1") < text.find("lock_2"));
  CHECK(text.find("context_1") < text.find("context_2"));
  CHECK(validate_lockset_sidecar(sample_model()).empty());
}

TEST_CASE("lockset validator rejects invalid references and duplicate ids") {
  auto model = sample_model();
  model.locks.push_back(model.locks.front());
  model.functions.front().memory_accesses.front().observations.front().must_lockset = {"missing_lock"};
  model.callback_bindings.push_back({"callback_2", "missing_function"});
  const auto errors = validate_lockset_sidecar(model);
  CHECK(std::any_of(errors.begin(), errors.end(), [](const std::string& error) {
    return error.find("duplicate lock id") != std::string::npos;
  }));
  CHECK(std::any_of(errors.begin(), errors.end(), [](const std::string& error) {
    return error.find("unknown lock") != std::string::npos;
  }));
  CHECK(std::any_of(errors.begin(), errors.end(), [](const std::string& error) {
    return error.find("unknown function") != std::string::npos;
  }));
}

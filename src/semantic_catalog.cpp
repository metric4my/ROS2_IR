#include "ros2sa/semantic_catalog.hpp"
#include "ros2sa/simple_json.hpp"

#include <cmath>
#include <fstream>
#include <sstream>

namespace ros2sa {
namespace {
const json::Value& required(const json::Value& object, const std::string& key) {
  const auto* value = object.get(key);
  if (!value) throw CatalogError("missing required semantics key: " + key);
  return *value;
}
std::string text(const json::Value& object, const std::string& key) {
  try { return required(object, key).string(); }
  catch (const json::Error& error) { throw CatalogError(key + ": " + error.what()); }
}
std::size_t index(const json::Value& object, const std::string& key) {
  double value;
  try { value = required(object, key).number(); }
  catch (const json::Error& error) { throw CatalogError(key + ": " + error.what()); }
  if (value < 0 || std::floor(value) != value) throw CatalogError(key + " must be a non-negative integer");
  return static_cast<std::size_t>(value);
}
std::optional<std::size_t> optional_index(const json::Value& object, const std::string& key) {
  return object.get(key) ? std::optional<std::size_t>(index(object, key)) : std::nullopt;
}
std::optional<std::string> optional_text(const json::Value& object, const std::string& key) {
  if (const auto* value = object.get(key)) return value->string();
  return std::nullopt;
}
std::unordered_set<std::string> string_set(const json::Value& root, const std::string& key) {
  std::unordered_set<std::string> result;
  try { for (const auto& value : required(root, key).array()) result.insert(value.string()); }
  catch (const json::Error& error) { throw CatalogError(key + ": " + error.what()); }
  return result;
}
std::unordered_set<std::string> optional_string_set(const json::Value& root, const std::string& key) {
  if (!root.get(key)) return {};
  return string_set(root, key);
}
}  // namespace

SemanticCatalog SemanticCatalog::from_json(const std::string& text_value) {
  SemanticCatalog result;
  try {
    const auto root = json::parse(text_value);
    if (!root.is_object()) throw CatalogError("semantics root must be an object");
    result.node_types_ = string_set(root, "node_types");
    result.executor_types_ = string_set(root, "executor_types");
    result.spin_apis_ = string_set(root, "spin_apis");
    result.executor_add_node_apis_ = optional_string_set(root, "executor_add_node_apis");
    result.executor_add_callback_group_apis_ = optional_string_set(root, "executor_add_callback_group_apis");
    result.executor_spin_apis_ = optional_string_set(root, "executor_spin_apis");
    const auto& group = required(root, "callback_group_factory");
    result.callback_group_factory_ = {text(group, "qualified_name"), index(group, "group_type_arg")};
    for (const auto& item : required(root, "callback_factories").array()) {
      CallbackFactoryDefinition definition{text(item, "qualified_name"), text(item, "kind"), index(item, "callback_arg"),
        optional_index(item, "options_arg"), optional_index(item, "callback_group_arg"), optional_text(item, "callback_group_field")};
      result.callback_factory_index_.emplace(definition.qualified_name, result.callback_factories_.size());
      result.callback_factories_.push_back(std::move(definition));
    }
  } catch (const CatalogError&) { throw; }
    catch (const json::Error& error) { throw CatalogError(error.what()); }
  return result;
}

SemanticCatalog SemanticCatalog::from_file(const std::string& path) {
  std::ifstream input(path);
  if (!input) throw CatalogError("cannot open semantics file: " + path);
  std::ostringstream buffer; buffer << input.rdbuf();
  return from_json(buffer.str());
}
bool SemanticCatalog::is_node_type(const std::string& name) const { return node_types_.count(name) != 0; }
bool SemanticCatalog::is_executor_type(const std::string& name) const { return executor_types_.count(name) != 0; }
bool SemanticCatalog::is_spin_api(const std::string& name) const { return spin_apis_.count(name) != 0; }
bool SemanticCatalog::is_executor_add_node_api(const std::string& name) const { return executor_add_node_apis_.count(name) != 0; }
bool SemanticCatalog::is_executor_add_callback_group_api(const std::string& name) const { return executor_add_callback_group_apis_.count(name) != 0; }
bool SemanticCatalog::is_executor_spin_api(const std::string& name) const { return executor_spin_apis_.count(name) != 0; }
const CallbackFactoryDefinition* SemanticCatalog::callback_factory(const std::string& name) const {
  const auto found = callback_factory_index_.find(name);
  return found == callback_factory_index_.end() ? nullptr : &callback_factories_[found->second];
}
}  // namespace ros2sa

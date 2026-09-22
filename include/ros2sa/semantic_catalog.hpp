#pragma once

#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ros2sa {

class CatalogError : public std::runtime_error { using std::runtime_error::runtime_error; };

struct CallbackGroupFactoryDefinition { std::string qualified_name; std::size_t group_type_arg = 0; };
struct CallbackFactoryDefinition {
  std::string qualified_name;
  std::string kind;
  std::size_t callback_arg = 0;
  std::optional<std::size_t> options_arg;
  std::optional<std::size_t> callback_group_arg;
  std::optional<std::string> callback_group_field;
};

class SemanticCatalog {
 public:
  static SemanticCatalog from_json(const std::string& text);
  static SemanticCatalog from_file(const std::string& path);
  bool is_node_type(const std::string& qualified_name) const;
  bool is_executor_type(const std::string& qualified_name) const;
  bool is_spin_api(const std::string& qualified_name) const;
  bool is_executor_add_node_api(const std::string& qualified_name) const;
  bool is_executor_add_callback_group_api(const std::string& qualified_name) const;
  bool is_executor_spin_api(const std::string& qualified_name) const;
  const CallbackFactoryDefinition* callback_factory(const std::string& qualified_name) const;
  const CallbackGroupFactoryDefinition& callback_group_factory() const { return callback_group_factory_; }
  const std::vector<CallbackFactoryDefinition>& callback_factories() const { return callback_factories_; }

 private:
  std::unordered_set<std::string> node_types_;
  std::unordered_set<std::string> executor_types_;
  std::unordered_set<std::string> spin_apis_;
  std::unordered_set<std::string> executor_add_node_apis_;
  std::unordered_set<std::string> executor_add_callback_group_apis_;
  std::unordered_set<std::string> executor_spin_apis_;
  CallbackGroupFactoryDefinition callback_group_factory_;
  std::vector<CallbackFactoryDefinition> callback_factories_;
  std::unordered_map<std::string, std::size_t> callback_factory_index_;
};

}  // namespace ros2sa

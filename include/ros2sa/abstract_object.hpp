#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace ros2sa {

enum class ObjectResolution { resolved, may_alias, unresolved };
enum class BaseObjectKind {
  instance,
  global_static,
  allocation_site,
  formal_this,
  formal_parameter,
  unresolved
};

struct DeclarationIdentity {
  std::string declaration_usr;
  std::string qualified_name;
  bool operator==(const DeclarationIdentity& other) const;
};

struct BaseObjectIdentity {
  BaseObjectKind kind = BaseObjectKind::unresolved;
  std::string symbol_id;
  std::string display_name;
  ObjectResolution resolution = ObjectResolution::unresolved;
  bool operator==(const BaseObjectIdentity& other) const;
};

struct AbstractObjectIdentity {
  BaseObjectIdentity base;
  std::vector<DeclarationIdentity> fields;
  ObjectResolution resolution = ObjectResolution::unresolved;
  std::string alias_class;

  std::string stable_key() const;
  std::string display_name() const;
  bool operator==(const AbstractObjectIdentity& other) const;
};

enum class FormalBaseKind { this_object, parameter, concrete, unresolved };

struct FormalObjectBase {
  FormalBaseKind kind = FormalBaseKind::unresolved;
  std::size_t parameter_index = 0;
  BaseObjectIdentity concrete_base;

  static FormalObjectBase this_object();
  static FormalObjectBase parameter(std::size_t index);
  static FormalObjectBase concrete(BaseObjectIdentity base);
  static FormalObjectBase unresolved();
};

struct RelativeObjectPath {
  FormalObjectBase base;
  std::vector<DeclarationIdentity> fields;
  std::string display_name() const;
};

struct ObjectBindingEnvironment {
  std::optional<AbstractObjectIdentity> receiver;
  std::map<std::size_t, AbstractObjectIdentity> parameters;
};

AbstractObjectIdentity bind_object_path(const RelativeObjectPath& path,
                                        const ObjectBindingEnvironment& bindings);

const char* to_string(ObjectResolution resolution);

}  // namespace ros2sa

#include "test.hpp"
#include "ros2sa/lock_semantic_model.hpp"

using namespace ros2sa;

namespace {
ResolvedLockOperation operation(std::string type, std::string member,
                                LockOperationRole role = LockOperationRole::member_call) {
  return {"usr:verified", std::move(type), std::move(member), role,
          LockConstructionTag::none, 1};
}
}

TEST_CASE("standard mutex member calls map to abstract acquire and release") {
  const auto& model = LockSemanticModel::standard_library();
  CHECK_EQ(model.classify(operation("std::mutex", "lock")).kind,
           AbstractLockOperationKind::acquire);
  CHECK_EQ(model.classify(operation("std::recursive_mutex", "unlock")).kind,
           AbstractLockOperationKind::release);
  CHECK_EQ(model.classify(operation("UserMutex", "lock")).kind,
           AbstractLockOperationKind::unknown_effect);
}

TEST_CASE("scoped guards model verified construction and destruction") {
  const auto& model = LockSemanticModel::standard_library();
  auto guard = operation("std::lock_guard<std::mutex>", "lock_guard",
                         LockOperationRole::constructor);
  CHECK_EQ(model.classify(guard).kind, AbstractLockOperationKind::scoped_acquire);
  guard.tag = LockConstructionTag::adopt_lock;
  CHECK_EQ(model.classify(guard).kind, AbstractLockOperationKind::adopt_ownership);
  guard.role = LockOperationRole::destructor;
  CHECK_EQ(model.classify(guard).kind, AbstractLockOperationKind::scoped_release);
  auto multi = operation("std::scoped_lock<std::mutex, std::mutex>", "scoped_lock",
                         LockOperationRole::constructor);
  multi.lock_argument_count = 2;
  CHECK_EQ(model.classify(multi).lock_argument_count, std::size_t{2});
  CHECK_EQ(model.classify(multi).kind, AbstractLockOperationKind::scoped_acquire);
}

TEST_CASE("unique lock roles preserve defer adopt try move and release") {
  const auto& model = LockSemanticModel::standard_library();
  auto unique = operation("std::unique_lock<std::mutex>", "unique_lock",
                          LockOperationRole::constructor);
  CHECK_EQ(model.classify(unique).kind, AbstractLockOperationKind::scoped_acquire);
  unique.tag = LockConstructionTag::defer_lock;
  CHECK_EQ(model.classify(unique).kind, AbstractLockOperationKind::deferred_owner);
  unique.tag = LockConstructionTag::adopt_lock;
  CHECK_EQ(model.classify(unique).kind, AbstractLockOperationKind::adopt_ownership);
  unique.tag = LockConstructionTag::try_to_lock;
  CHECK_EQ(model.classify(unique).kind, AbstractLockOperationKind::try_acquire);
  unique.role = LockOperationRole::move_constructor;
  CHECK_EQ(model.classify(unique).kind, AbstractLockOperationKind::transfer_ownership);
  unique.role = LockOperationRole::member_call;
  CHECK_EQ(model.classify(operation("std::unique_lock<std::mutex>", "lock")).kind,
           AbstractLockOperationKind::acquire);
  CHECK_EQ(model.classify(operation("std::unique_lock<std::mutex>", "unlock")).kind,
           AbstractLockOperationKind::release);
  CHECK_EQ(model.classify(operation("std::unique_lock<std::mutex>", "release")).kind,
           AbstractLockOperationKind::abandon_ownership);
  unique.role = LockOperationRole::destructor;
  CHECK_EQ(model.classify(unique).kind, AbstractLockOperationKind::scoped_release);
}

TEST_CASE("unsupported lock overload is unresolved rather than guessed") {
  const auto& model = LockSemanticModel::standard_library();
  auto unsupported = operation("std::unique_lock<std::mutex>", "unique_lock",
                               LockOperationRole::constructor);
  unsupported.tag = LockConstructionTag::unsupported;
  CHECK_EQ(model.classify(unsupported).kind, AbstractLockOperationKind::unknown_effect);
  unsupported.canonical_decl_usr.clear();
  CHECK_EQ(model.classify(unsupported).kind, AbstractLockOperationKind::unknown_effect);
}

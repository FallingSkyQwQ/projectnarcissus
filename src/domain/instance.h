// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_DOMAIN_INSTANCE_H_
#define NARCISSUS_DOMAIN_INSTANCE_H_

#include <cstdint>
#include <string>

namespace narcissus::domain {
struct InstanceSummary {
  std::string id;
  std::string name;
  std::string version;
  std::string directory = {};
  std::int64_t created_at = 0;
  bool operator==(const InstanceSummary&) const = default;
};
}  // namespace narcissus::domain
#endif  // NARCISSUS_DOMAIN_INSTANCE_H_

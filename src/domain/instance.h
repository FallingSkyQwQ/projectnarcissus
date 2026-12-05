// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_DOMAIN_INSTANCE_H_
#define NARCISSUS_DOMAIN_INSTANCE_H_

#include <string>

namespace narcissus::domain {

struct InstanceSummary {
  std::string id;
  std::string name;
  std::string version;
};

}  // namespace narcissus::domain

#endif  // NARCISSUS_DOMAIN_INSTANCE_H_

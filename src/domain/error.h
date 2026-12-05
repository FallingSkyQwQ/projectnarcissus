// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_DOMAIN_ERROR_H_
#define NARCISSUS_DOMAIN_ERROR_H_

#include <map>
#include <string>

namespace narcissus::domain {
// Boundaries sanitize messages/context before persistence or presentation.
// Codes are stable machine-readable keys; never put secrets in a code.
struct Error {
  std::string code;
  std::string message;
  std::map<std::string, std::string> context;
  explicit operator bool() const { return !code.empty(); }
  bool operator==(const Error&) const = default;
};
}  // namespace narcissus::domain
#endif  // NARCISSUS_DOMAIN_ERROR_H_

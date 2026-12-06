// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_VERSIONS_METADATA_RULES_H_
#define NARCISSUS_QT_VERSIONS_METADATA_RULES_H_
#include "qt/versions/version_types.h"
namespace narcissus::qt {
VersionResult<RuleSet> ParseMetadataRules(const QJsonValue& json,
                                          MetadataLimits limits = {});
VersionResult<bool> RulesAllow(const RuleSet& rules,
                               const RuleEnvironment& environment);
QString MetadataOsName(LaunchOs os);
QString NativeArchBits(LaunchArchitecture architecture);
VersionResult<QStringList> TokenizeLegacyArguments(const QString& arguments,
                                                   MetadataLimits limits = {});
namespace versions_internal {
VersionResult<QList<MetadataArgument>> ParseArgumentArray(
    const QJsonValue& json, const MetadataLimits& limits);
bool ValidRuleEnvironment(const RuleEnvironment& environment);
}  // namespace versions_internal
}  // namespace narcissus::qt
#endif  // NARCISSUS_QT_VERSIONS_METADATA_RULES_H_

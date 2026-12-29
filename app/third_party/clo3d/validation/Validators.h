#pragma once
#include <string>
#include <vector>

namespace clo3d {

enum class IssueSeverity { INFO, WARNING, ERR };

struct ValidationIssue {
    std::string code;
    IssueSeverity severity = IssueSeverity::ERR;
    std::string message;
    std::string entityId;
};

struct ValidationResult {
    bool valid = true;
    std::vector<ValidationIssue> issues;
};

} // namespace clo3d

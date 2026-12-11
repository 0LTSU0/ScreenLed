#ifndef ALGOCONFIG_BASE_H
#define ALGOCONFIG_BASE_H

#include <vector>

template <typename Struct, typename Member>
struct FieldInfo {
    const char* label;
    Member Struct::* ptr;
    double minVal = 0;
    double maxVal = 0;
    double step   = 1;
    bool hasRange = false;
};

template <typename Value>
struct DropdownOption {
    const char* label;
    Value value;
};

template <typename Struct, typename Member>
struct DropdownFieldInfo {
    const char* label;
    Member Struct::* ptr;
    std::vector<DropdownOption<Member>> options;
};

template <typename Struct, typename Member>
auto makeDropdownField(
    const char* label,
    Member Struct::* ptr,
    std::initializer_list<DropdownOption<Member>> options)
{
    return DropdownFieldInfo<Struct, Member>{
        label,
        ptr,
        std::vector<DropdownOption<Member>>(options)
    };
}

// Basic field, no explicit range (widgets fall back to sane defaults).
#define FIELD(StructType, member, label) \
FieldInfo<StructType, decltype(StructType::member)>{label, &StructType::member}

// Field with an explicit min/max/step (useful for spin boxes).
#define FIELD_RANGE(StructType, member, label, lo, hi, stepVal) \
FieldInfo<StructType, decltype(StructType::member)>{label, &StructType::member, lo, hi, stepVal, true}

// For dropdown type select
#define FIELD_DROPDOWN(StructType, member, label, ...) \
makeDropdownField(label, &StructType::member, { __VA_ARGS__ })

#endif // ALGOCONFIG_BASE_H

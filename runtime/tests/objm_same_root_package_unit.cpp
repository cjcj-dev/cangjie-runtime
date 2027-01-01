// Standalone unit for the package comparison in ObjectModel/MClass.cpp IsSamePackage.
// - SUSPECT-02: the original IsSameRootPackage walked past NUL when two names were
//   equal and had no '.' / ':' separator.
// - cangjie_runtime issue 1990: types from different subpackages of one root package
//   must not count as the same package, or extensions found through super types are missed.
//
// Compile:
//   clang++ -std=c++14 -O0 -fsanitize=address runtime/tests/objm_same_root_package_unit.cpp -o /tmp/objm_root

#include <cstdio>
#include <cstring>

namespace {

bool PreFixIsSameRoot(const char* name1, const char* name2, bool* walkedPastNul)
{
    *walkedPastNul = false;
    unsigned pos = 0;
    char ch = name1[pos];
    while (ch == name2[pos]) {
        if (ch == '.' || ch == ':') {
            return true;
        }
        if (ch == '\0') {
            *walkedPastNul = true;
            return false;
        }
        ++pos;
        ch = name1[pos];
        if ((ch == ':' && name2[pos] == '.') || (ch == '.' && name2[pos] == ':')) {
            return true;
        }
    }
    return false;
}

// Copy of the product algorithm.
bool IsSamePackage(const char* name1, const char* name2)
{
    unsigned pos = 0;
    while (name1[pos] != '\0' && name1[pos] == name2[pos]) {
        if (name1[pos] == ':') {
            return true;
        }
        ++pos;
    }
    return false;
}

} // namespace

int main()
{
    int fail = 0;
    auto check = [&](const char* name, bool cond) {
        std::printf("CHECK %s %s\n", name, cond ? "PASS" : "FAIL");
        if (!cond) {
            ++fail;
        }
    };

    bool walked = false;
    check("pre_equal_A_walks_past_nul", !PreFixIsSameRoot("A", "A", &walked) && walked);
    check("pre_sibling_subpackages_true", PreFixIsSameRoot("std.a:X", "std.b:Y", &walked));
    check("equal_without_separator_false", !IsSamePackage("A", "A"));
    check("same_root_package_true", IsSamePackage("pkg:A", "pkg:B"));
    check("same_subpackage_true", IsSamePackage("std.a:X", "std.a:Y"));
    check("sibling_subpackages_false", !IsSamePackage("std.a:X", "std.b:Y"));
    check("root_and_subpackage_false", !IsSamePackage("std:X", "std.b:Y"));
    check("subpackage_and_root_false", !IsSamePackage("std.b:Y", "std:X"));
    check("nested_subpackage_false", !IsSamePackage("std.a:X", "std.a.b:Y"));
    check("name_prefix_false", !IsSamePackage("stda:X", "std:X"));
    check("different_false", !IsSamePackage("A", "B"));

    std::printf("OBJM_SAME_ROOT_PACKAGE result=%s fails=%d\n", fail == 0 ? "PASS" : "FAIL", fail);
    return fail == 0 ? 0 : 1;
}

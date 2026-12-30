// cf_wide_private_member.cpp — in JSON_REFLECTION_NAMESPACE_UNCONSTRAINED
// mode, a namespace `using` opts eligible flat structs in, but a type with a
// private member is excluded by the structural constraint, so it keeps the
// library's ordinary "no serialization path" error.
// EXPECT-DIAG: non-scalar type
#define JSON_REFLECTION_NAMESPACE_UNCONSTRAINED

#include <nlohmann/reflection_namespace.hpp>

namespace dm
{
struct bad
{
    int visible{};

private:
    int hidden{};
};

using nlohmann::reflection::to_json;
using nlohmann::reflection::from_json;
} // namespace dm

int main()
{
    nlohmann::json j = dm::bad{}; // must not compile
    (void)j;
}

// fcp_context: the "context matters" test (bench/context.hpp). Not implemented yet: it prints its
// usage and exits 2.
#include <cstdio>

int main()
{
    std::fprintf(stderr, "usage: fcp_context --out DIR [--run K] [--radix8-unit] [--max-load15 X]\n"
                         "       fcp_context --smoke --out DIR\n"
                         "       fcp_context --list [--radix8-unit]\n");
    return 2;
}

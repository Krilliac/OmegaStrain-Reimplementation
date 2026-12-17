#include "mp_node_cli.h"

#include <iostream>
#include <new>
#include <string_view>
#include <vector>

int main(const int argc, char** const argv)
{
    try
    {
        std::vector<std::string_view> args;
        if (argc > 1)
        {
            args.reserve(static_cast<std::size_t>(argc - 1));
            for (int i = 1; i < argc; ++i)
                args.emplace_back(argv[i] != nullptr ? argv[i] : "");
        }
        return omega::mp_node::RunMpNodeCli(args, std::cout, std::cerr);
    }
    catch (const std::bad_alloc&)
    {
        std::cerr << "omega_mp_node failed: allocation_failed\n";
        return omega::mp_node::kExitRuntimeFailure;
    }
    catch (...)
    {
        std::cerr << "omega_mp_node failed: unexpected_exception\n";
        return omega::mp_node::kExitRuntimeFailure;
    }
}

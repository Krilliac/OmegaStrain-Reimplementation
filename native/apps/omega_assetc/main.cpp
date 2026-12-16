#include "assetc_commands.h"

#include <iostream>
#include <string_view>
#include <vector>

int main(const int argc, char** const argv)
{
    std::vector<std::string_view> args;
    if (argc > 1)
    {
        args.reserve(static_cast<std::size_t>(argc - 1));
        for (int i = 1; i < argc; ++i)
            args.emplace_back(argv[i] != nullptr ? argv[i] : "");
    }
    return omega::assetc::RunAssetcCli(args, std::cout, std::cerr);
}

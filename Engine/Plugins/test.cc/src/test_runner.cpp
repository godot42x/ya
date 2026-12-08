#include "framework.h"

#include <iostream>


int main(int argc, char *argv[])
{
    auto path = "build/windows/x64/debug/test.cc.lib";  // relative to the workspace root


    std::cout << "Found " << TestFramework::TestRegistry::GetTestCount() << " tests" << std::endl;

    bool success = TestFramework::TestRegistry::RunAllTests();

    return success ? 0 : 1;
}

#pragma once

#include <chrono>
#include <functional>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#if defined(_WIN32) and defined(BUILD_SHARED_TEST_CC)
    #if defined(TEST_CC_BUILD_SHARED)
        #define TEST_CC_API __declspec(dllimport)
    #else
        #define TEST_CC_API __declspec(dllexport)
    #endif
#else
    #define TEST_CC_API
#endif



namespace TestFramework
{

// Test result structure
struct TestResult
{
    std::string name;
    bool        passed      = false;
    double      elapsedMs   = 0.0;
    std::string output;
    std::string errorMsg;
};

class TestRegistry
{
  public:
    using TestFunction = std::function<bool()>;

    static void                     RegisterTest(const std::string &name, TestFunction testFunc, const std::string &file, int line);
    static bool                     RunTest(const std::string &name);
    static TestResult               RunTestWithResult(const std::string &name);
    static bool                     RunAllTests();
    static std::vector<TestResult>  RunAllTestsWithResults();
    static std::vector<std::string> GetTestNames();
    static std::string              GetTestLocation(const std::string &name);
    static bool                     HasTest(const std::string &name);
    static int                      GetTestCount();
    static TestResult               GetLastResult(const std::string &name);

  private:
    static std::map<std::string, TestFunction> &GetTests();
    static std::map<std::string, std::string>  &GetLocations();
    static std::map<std::string, TestResult>   &GetResults();
};

// Test case helper structure
template <typename TestClass>
struct TestCaseRegistrar
{
    TestCaseRegistrar(const std::string &name, const std::string &file, int line)
    {
        TestRegistry::RegisterTest(name, []() -> bool { return TestClass::Run(); }, file, line);
    }
};
} // namespace TestFramework

// Test macros
#define TEST_CASE(name)                                      \
    class TestCase_##name                                    \
    {                                                        \
      public:                                                \
        static bool Run();                                   \
    };                                                       \
    static TestFramework::TestCaseRegistrar<TestCase_##name> \
         registrar_##name(#name, __FILE__, __LINE__);        \
    bool TestCase_##name::Run()

#define TEST_ASSERT(condition)                                                                               \
    do {                                                                                                     \
        if (!(condition)) {                                                                                  \
            std::cout << "ASSERTION FAILED: " #condition " at " << __FILE__ << ":" << __LINE__ << std::endl; \
            return false;                                                                                    \
        }                                                                                                    \
    } while (0)

#define TEST_ASSERT_EQ(expected, actual)                                                        \
    do {                                                                                        \
        if ((expected) != (actual)) {                                                           \
            std::cout << "ASSERTION FAILED: expected " << (expected) << " but got " << (actual) \
                      << " at " << __FILE__ << ":" << __LINE__ << std::endl;                    \
            return false;                                                                       \
        }                                                                                       \
    } while (0)

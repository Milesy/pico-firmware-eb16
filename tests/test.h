/* A very small test harness. */
#ifndef EB16_TEST_H
#define EB16_TEST_H

#include <stdio.h>
#include <stdlib.h>

static int test_failures;
static long test_checks;
static const char *test_name = "";

#define CHECK_EQ(got, want)                                                  \
    do {                                                                     \
        long long g_ = (long long)(got), w_ = (long long)(want);             \
        test_checks++;                                                       \
        if (g_ != w_) {                                                      \
            if (test_failures++ < 40)                                        \
                fprintf(stderr, "%s:%d [%s] %s = %lld, want %lld\n",         \
                        __FILE__, __LINE__, test_name, #got, g_, w_);        \
        }                                                                    \
    } while (0)

#define CHECK(cond) CHECK_EQ(!!(cond), 1)

static inline int test_report_for(const char *file)
{
    printf("%s: %ld checks, %d failures\n", file, test_checks, test_failures);
    return test_failures ? EXIT_FAILURE : EXIT_SUCCESS;
}

#define test_report() test_report_for(__FILE__)

#endif

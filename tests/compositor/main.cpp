#include "cases.hpp"
#include "testing.hpp"

int main() {
    run_frame_plan_tests();
    run_frame_scheduler_tests();
    return vesper::testing::failure_count() == 0 ? 0 : 1;
}

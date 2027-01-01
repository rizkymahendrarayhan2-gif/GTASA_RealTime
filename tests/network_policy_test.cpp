#include "network_policy.h"
#include <cassert>
#include <iostream>
int main() {
    using rtw::RetryDelaySeconds;
    assert(RetryDelaySeconds(0) == 60);
    assert(RetryDelaySeconds(1) == 60);
    assert(RetryDelaySeconds(2) == 120);
    assert(RetryDelaySeconds(3) == 240);
    assert(RetryDelaySeconds(4) == 300);
    assert(RetryDelaySeconds(5) == 300);
    assert(RetryDelaySeconds(100) == 300);
    std::cout << "network retry policy tests passed\n";
}

#include "receiver/timed_route.hpp"
#include <iostream>

int main() {
    receiver::TimedRoute route;
    double x, y, dt, gain;
    int strength;
    while (std::cin >> x >> y >> dt >> strength >> gain) {
        auto delta = route.step(x, y, dt, strength, 1, gain, gain, -32, 32, -32, 32);
        std::cout << delta.x << ' ' << delta.y << '\n';
    }
    return std::cin.eof() ? 0 : 1;
}

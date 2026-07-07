#include <string>
#include <vector>

// Sample file để test clang_parser

enum class Color { Red, Green, Blue };

struct Point {
    float x, y;
};

class Shape {
public:
    virtual float area() const = 0;
    virtual ~Shape() = default;

protected:
    Color color_;
};

class Circle : public Shape {
public:
    explicit Circle(float radius) : radius_(radius) {}

    float area() const override {
        return 3.14159f * radius_ * radius_;
    }

private:
    float radius_;
};

float distance(Point a, Point b) {
    float dx = a.x - b.x;
    float dy = a.y - b.y;
    return dx * dx + dy * dy;
}

template<typename T>
T clamp(T val, T lo, T hi) {
    return val < lo ? lo : (val > hi ? hi : val);
}

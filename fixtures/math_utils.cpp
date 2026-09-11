#include <cstddef>

struct Point {
    int x;
    int y;
};

struct Data {
    Point points[5];
    int count;
};

int processData(const Data &data, const Point *p) {
    if (data.count == 5) {
        int sum = data.points[0].x + data.points[4].y;
        if (p != nullptr) {
            return p->x + sum;
        }
    }
    return -1;
}

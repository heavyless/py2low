class Vec2:
    def __init__(self, x: float, y: float):
        self.x = x
        self.y = y

    def dot(self, ox: float, oy: float) -> float:
        return self.x * ox + self.y * oy

    def scale(self, f: float):
        self.x = self.x * f
        self.y = self.y * f

v = Vec2(3.0, 4.0)
print(v.x, v.y, v.dot(3.0, 4.0))
v.scale(2.5)
print(v.x, v.y)

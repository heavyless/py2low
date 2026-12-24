def fib(n: int) -> int:
    if n <= 1:
        return n
    return fib(n - 1) + fib(n - 2)

def fib_iter(n: int) -> int:
    a = 0
    b = 1
    for i in range(n):
        a, b = b, a + b
    return a

def scale(x: int, k: int = 3) -> int:
    return x * k

for i in range(10):
    print(i, fib(i), fib_iter(i))

print(scale(7), scale(7, 5))

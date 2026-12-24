total = 0
i = 0
while i < 20:
    i += 1
    if i % 2 == 0:
        continue
    if i > 15:
        break
    total += i
print(total)

s = 0
for k in range(10, 0, -2):
    s += k
print(s)

for r in range(1, 4):
    acc = 0
    for c in range(1, 4):
        acc += r * c
    print(r, acc)

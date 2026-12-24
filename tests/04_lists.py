nums = [10, 20, 30]
nums.append(40)
nums[1] = 25
print(len(nums), nums[0], nums[-1], sum(nums))

total = 0
for x in nums:
    total += x * 2
print(total)

fs = [1.5, 2.5, 3.0]
fs.append(4.25)
print(len(fs), fs[-1], sum(fs))

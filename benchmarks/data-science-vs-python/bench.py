"""Standard-library reference for the four bench.pino workloads."""

import csv
import math
import time


def matmul(a, b):
    n = len(b[0])
    out = []
    for row in a:
        acc = [0.0] * n
        for factor, right in zip(row, b):
            for j in range(n):
                acc[j] += factor * right[j]
        out.append(acc)
    return out


def matmul_128():
    a = [float(i * 7 % 19 - 9) for i in range(16384)]
    b = [float(i * 3 % 13 - 6) for i in range(16384)]
    result = matmul([a[i:i+128] for i in range(0, len(a), 128)],
                    [b[i:i+128] for i in range(0, len(b), 128)])
    return sum(int(v) * ((128 * i + j) % 97 + 1)
               for i, row in enumerate(result) for j, v in enumerate(row))


def parse_int_rows(text):
    rows = csv.reader(text.splitlines())
    next(rows)
    return [(int(k), int(v)) for k, v in rows]


def dataframe_etl():
    lines = ["key,amount"] + [f"{i % 64},{i * 17 % 101}" for i in range(10000)]
    rows = parse_int_rows("\n".join(lines))
    filtered = [(k, v) for k, v in rows if v >= 25]
    grouped = {}
    for key, amount in filtered:
        grouped[key] = grouped.get(key, 0.0) + amount
    lookup = ["key,weight"] + [f"{i},{i + 1}" for i in range(64)]
    weights = dict(parse_int_rows("\n".join(lookup)))
    joined = [(k, total, weights[k]) for k, total in grouped.items() if k in weights]
    return sum(int(total) * weight for _, total, weight in joined)


def random_values(seed):
    state = abs(seed) % 2147483646 + 1
    while True:
        state = state * 48271 % 2147483647
        yield state / 2147483647.0


def dot(a, b):
    return sum(x * y for x, y in zip(a, b))


def ols(x, y):
    # Centered, reorthogonalized modified Gram-Schmidt and back substitution.
    n = len(x[0])
    means = [sum(col) / len(x) for col in zip(*x)]
    center = sum(y) / len(y)
    target = [v - center for v in y]
    q = []
    r = [[0.0] * n for _ in range(n)]
    for j in range(n):
        col = [row[j] - means[j] for row in x]
        for _ in range(2):
            for k, basis in enumerate(q):
                projection = dot(basis, col)
                r[k][j] += projection
                col = [v - projection * u for v, u in zip(col, basis)]
        r[j][j] = math.sqrt(dot(col, col))
        q.append([v / r[j][j] for v in col])
    beta = [dot(basis, target) for basis in q]
    for i in reversed(range(n)):
        beta[i] = (beta[i] - dot(r[i][i+1:], beta[i+1:])) / r[i][i]
    intercept = center - dot(beta, means)
    errors = [v - (dot(row, beta) + intercept) for row, v in zip(x, y)]
    rss = dot(errors, errors)
    return intercept, beta, 1 - rss / dot(target, target), math.sqrt(rss / len(y))


def distance(a, b):
    return sum((u - v) * (u - v) for u, v in zip(a, b))


def kmeans(x):
    rng = random_values(42)
    centers = [x[int(next(rng) * len(x))]]
    nearest = [math.inf] * len(x)
    for _ in range(3):
        nearest = [min(d, distance(row, centers[-1])) for row, d in zip(x, nearest)]
        threshold = next(rng) * sum(nearest)
        for row, d in zip(x, nearest):
            threshold -= d
            if threshold < 0:
                centers.append(row)
                break
    labels = []
    for step in range(21):
        assigned = []
        inertia = 0.0
        for row in x:
            costs = [distance(row, c) for c in centers]
            cost = min(costs)
            assigned.append(costs.index(cost))
            inertia += cost
        if assigned == labels or step == 20:
            return assigned, inertia
        labels = assigned
        counts = [0] * 4
        totals = [[0.0] * 4 for _ in range(4)]
        for row, c in zip(x, labels):
            counts[c] += 1
            for j, v in enumerate(row):
                totals[c][j] += v
        centers = [[v / n for v in row] if n else old
                   for n, row, old in zip(counts, totals, centers)]


def stats_kmeans():
    x = [[float(i % 4 * 100 + i % 11), float(i * 7 % 13),
          float(i * 5 % 17), float(i * 3 % 19)] for i in range(4000)]
    y = [3 + 2 * a - b + 4 * c - 5 * d for a, b, c, d in x]
    intercept, beta, _, _ = ols(x, y)
    labels, inertia = kmeans(x)
    return (round(intercept * 1000) + round(inertia * 1000)
            + sum(round(v * 1000) * (j + 1) for j, v in enumerate(beta))
            + sum((i + 1) * label for i, label in enumerate(labels)))


class Linear:
    def __init__(self, inputs, outputs, seed):
        rng = random_values(seed)
        limit = math.sqrt(6.0 / (inputs + outputs))
        self.w = [[(2 * next(rng) - 1) * limit for _ in range(outputs)]
                  for _ in range(inputs)]
        self.b = [0.0] * outputs

    def forward(self, x):
        return [[v + b for v, b in zip(row, self.b)] for row in matmul(x, self.w)]

    def backward(self, x, grad):
        dx = matmul(grad, list(zip(*self.w)))
        self.dw = matmul(list(zip(*x)), grad)
        self.db = [sum(col) for col in zip(*grad)]
        return dx

    def update(self, rate):
        self.w = [[v - rate * g for v, g in zip(row, dw)]
                  for row, dw in zip(self.w, self.dw)]
        self.b = [v - rate * g for v, g in zip(self.b, self.db)]


def relu(x):
    return [[max(v, 0.0) for v in row] for row in x]


def mlp_train():
    x = [[float(i % 2), float(i // 2 % 2)] for i in range(128)]
    labels = [i % 2 ^ (i // 2 % 2) for i in range(128)]
    first, second = Linear(2, 16, 42), Linear(16, 2, 43)
    for _ in range(100):
        z = first.forward(x)
        h = relu(z)
        logits = second.forward(h)
        loss = 0.0
        grad = []
        for row, label in zip(logits, labels):
            top = max(row)
            weights = [math.exp(v - top) for v in row]
            total = sum(weights)
            loss += (top - row[label]) + math.log(total)
            grad.append([(v / total - (j == label)) / len(x)
                         for j, v in enumerate(weights)])
        loss /= len(x)
        dh = second.backward(h, grad)
        dz = [[g if v > 0 else 0.0 for v, g in zip(row, ds)] for row, ds in zip(z, dh)]
        first.backward(x, dz)
        first.update(0.2)
        second.update(0.2)
    logits = second.forward(relu(first.forward(x)))
    return round(loss * 1000000) + sum((i + 1) * row.index(max(row))
                                       for i, row in enumerate(logits))


def measure(workload, repetitions):
    expected = workload()
    for _ in range(3):
        start = time.perf_counter()
        for _ in range(repetitions):
            if workload() != expected:
                raise ValueError("Nondeterministic checksum")
        elapsed = (time.perf_counter() - start) * 1000
        print(workload.__name__, elapsed / repetitions, expected)


if __name__ == "__main__":
    measure(matmul_128, 12)
    measure(dataframe_etl, 2)
    measure(stats_kmeans, 5)
    measure(mlp_train, 1)

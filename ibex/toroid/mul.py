"""Fixed multiplications by a^k in the field of 2^39 (a^39 = a^4 + 1), as nets of XOR."""
M = (1 << 39) - 1
def by(v, k):
    for _ in range(k): v = ((v << 1) & M) ^ (0x11 if v >> 38 & 1 else 0)
    return v
with open("mul.v", "w") as f:
    for k in (1, 2, 3, 4, 6, 8, 12, 16, 32, 64, 128):
        cols = [by(1 << i, k) for i in range(39)]
        f.write(f"module mul{k}(input wire [38:0] x, output wire [38:0] y);\n")
        for o in range(39): f.write(f"  assign y[{o}] = " + " ^ ".join(f"x[{i}]" for i in range(39) if cols[i] >> o & 1) + ";\n")
        f.write("endmodule\n")
    for e in (1, 2, 4):
        f.write(f"module mulb{e}(input wire [38:0] x, output wire [38:0] y); wire [38:0] z; mul{3 * e} u(x, z); assign y = x ^ z; endmodule\n")
seen = set(); b = 1
for k in range(8):
    w = b
    for i in range(256): seen.add(w); w = by(w, 1)
    b ^= by(b, 3)
print("different weights:", len(seen)); assert len(seen) == 2048 and 0 not in seen

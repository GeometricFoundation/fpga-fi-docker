"""The nets that yosys made, as plain lists: 0 and 1 are constants, then inputs, flip-flops, and gates in an order in which they can be computed."""
import json, glob
OP = {"$_NOT_": 0, "$_AND_": 1, "$_OR_": 2, "$_XOR_": 3}
for f in sorted(glob.glob("*.json")):
    name = f[:-5]; mod = max(json.load(open(f))["modules"].values(), key=lambda m: len(m["cells"])); num = {"0": 0, "1": 1, "x": 0}; n = 2; regs = []; gates = {}; pins = 0
    for q, x in mod["ports"].items():
        if x["direction"] == "input":
            for i in x["bits"]: num[i] = n; n += 1; pins += 1
    names = {}
    for q, x in mod["netnames"].items():
        for k, i in enumerate(x["bits"]):
            if i not in names or q.count("$") < names[i].count("$"): names[i] = f"{q}[{k}]" if len(x["bits"]) > 1 else q
    for c in mod["cells"].values():
        k = c["connections"]
        if c["type"] == "$_DFF_P_": num[k["Q"][0]] = n; regs.append((n, k["D"][0], names[k["Q"][0]])); n += 1
        elif c["type"] in OP: gates[k["Y"][0]] = (OP[c["type"]], k["A"][0], k["B"][0] if "B" in k else "0")
        else: raise SystemExit(name + " cell " + c["type"])
    out = []
    for root in gates:
        todo = [root]
        while todo:
            y = todo[-1]
            if y in num: todo.pop(); continue
            need = [i for i in gates[y][1:] if i not in num]
            if need: todo += need; continue
            num[y] = n; out.append(gates[y]); n += 1; todo.pop()
    with open(name + ".net", "w") as w:
        w.write(f"{n} {pins} {len(regs)} {len(out)}\n")
        for o, a, b in out: w.write(f"{o} {num[a]} {num[b]}\n")
        for q, d, z in regs: w.write(f"{q} {num[d]} {z}\n")
        for q, x in mod["ports"].items(): w.write(f"{q} {len(x['bits'])} " + " ".join(str(num[i]) for i in x["bits"]) + "\n")
    print(name, "nodes", n, "gates", len(out), "flip-flops", len(regs))

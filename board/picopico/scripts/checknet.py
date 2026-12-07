import re, sys
s = open(sys.argv[1]).read()
nets = s[s.index("(nets"):]
actual = {}
for m in re.finditer(r'\(net \(code "\d+"\) \(name "([^"]*)"\)(.*?)\)\s*(?=\(net |\)\s*\)\s*$)', nets, re.S):
    for r, p in re.findall(r'\(node \(ref "([^"]+)"\) \(pin "([^"]+)"\)', m.group(2)):
        actual[(r, p)] = m.group(1)
groups = {}
bad = 0
for line in open(sys.argv[2]):
    ref, pin, net = line.split()
    got = actual.get((ref, pin))
    if net == "None":
        if got and not got.startswith("unconnected"):
            print("should be NC:", ref, pin, got); bad += 1
        continue
    if got is None:
        print("missing:", ref, pin); bad += 1; continue
    groups.setdefault(net, set()).add(got.lstrip("/"))
for net, gots in groups.items():
    if len(gots) != 1 or (gots != {net} ):
        print("net", net, "->", gots); bad += 1
print("problems:", bad, "nets:", len(groups))

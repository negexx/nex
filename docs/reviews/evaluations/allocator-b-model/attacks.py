import importlib.util, random, sys
spec = importlib.util.spec_from_file_location("m", sys.argv[1]); m = importlib.util.module_from_spec(spec)
sys.modules["m"] = m; spec.loader.exec_module(m)
P, F = m.Param, m.Function
H, O, A, D, B, S = m.HANDLE, m.OWNER, m.ARENA, m.DOC, m.BOOK, m.SINK
def main(*body): return F("main", [], None, None, list(body))
def fn(name, params, body, result=None, named=None, throws=False):
    return F(name, params, result, named, body, throws)
new = lambda v, a: [("handle_of", "h" + v, a), ("new", v, "h" + v)]
make = fn("make", [P("p0", "edit", A)], [*new("v", "p0"), ("return", "v")], O)
store = fn("store", [P("p0", "edit", A), P("p1", "edit", O)], [*new("v", "p0"), ("push", "p1", "v")])
init = fn("init", [P("p0", "edit", D)], [*new("v", "p0"), ("swap_nodes", "w", "p0", "v")])
both = fn("both", [P("p0", "take", O), P("p1", "edit", A)], [("reset", "p1")])
bothh = fn("bothh", [P("p0", "read", H), P("p1", "edit", A)], [("new", "v", "p0"), ("reset", "p1")])
temp = fn("temp", [P("p0", "edit", S)], [("arena", "a"), *new("v", "a"), ("invoke", "p0", "v")])
gen = [("heap", "g"), ("new", "k", "g")]
attack = {
 "H1 result of edit Arena": ("self", [make], main(("arena","a"),("call","r","make",["a"]),("reset","a"))),
 "H1 edit out": ("self", [store], main(*gen,("arena","a"),("call","_","store",["a","k"]),("reset","a"))),
 "H1 doc.init then move": ("self", [init], main(*gen,("doc","d","k"),("call","_","init",["d"]),("move","e","d"))),
 "H2 take v, edit arena": ("incall", [both], main(("arena","a"),*new("v","a"),("call","_","both",["v","a"]))),
 "H2 handle, edit arena": ("incall", [bothh], main(("arena","a"),("handle_of","h","a"),("call","_","bothh",["h","a"]))),
 "H3 write through a loan": ("alias", [], main(*gen,("arena","a"),*new("v","a"),("with_edit","e","k",[("push","e","v")]),("reset","a"))),
 "H3 assign through a loan": ("alias", [], main(*gen,("arena","a"),*new("v","a"),("with_edit","e","k",[("assign","e","v")]),("reset","a"))),
 "H4 callee gives op its own arena": ("sink", [temp], main(*gen,("call","_","temp",["k"]))),
 "H5 shared cell": ("shared", [], main(("shared","s"),("share","t","s"),("scope",[("arena","a"),*new("v","a"),("share","u","t"),("put","u","v")]))),
 "H6 temporary arena": ("temp", [], main(("temp","v"))),
 "H7 waiting operand": ("pending", [], main(("arena","a"),("handle_of","h","a"),("pend","h","a"))),
 "H8 error exit": ("early", [], main(*gen,("scope",[("arena","a"),*new("v","a"),("assign","k","v"),("early",),("heap","g2"),("new","n","g2"),("assign","k","n")]))),
 "H9 assign the arena": ("renew", [], main(("heap","g"),("arena","a"),*new("v","a"),("renew","a","g"))),
 "book reset": ("bookreset", [], main(("book","b"),("reset","b"))),
}
swapin = fn("fill", [P("p0", "edit", B)], [*new("v", "p0"), ("swap_nodes", "w", "p0", "v")])
giveb = fn("giveb", [], [("book","b"),("call","_","fill",["b"]),("return","b")], B)
enc = fn("enc", [P("p0","edit",O,frozenset()), P("p1","edit",O)], [])
encd = fn("encd", [P("p0","edit",O), P("p1","edit",O)], [])
safe = {
 "book built, filled, returned, moved, read": ([swapin, giveb], main(("call","r","giveb",[]),("move","s","r"),("call","_","fill",["s"]),("handle_of","h","s"),("new","t","h"))),
 "edit out `from static`, arena scratch": ([enc], main(*gen,("scope",[("arena","a"),*new("v","a"),("call","_","enc",["k","v"])]))),
 "same without the clause (expect rejected)": ([encd], main(*gen,("scope",[("arena","a"),*new("v","a"),("call","_","encd",["k","v"])]))),
 "make with `from p0`": ([fn("make",[P("p0","edit",A)],[*new("v","p0"),("return","v")],O,frozenset(["p0"]))], main(("arena","a"),("call","r","make",["a"]),("push","r2","r")) if 0 else main(("arena","a"),("call","r","make",["a"]))),
 "end then reset": ([], main(("arena","a"),*new("v","a"),("end","v"),("reset","a"))),
}
def check(fs, mainf, skip):
    table = {}
    for f in [*fs, mainf]:
        try: m.Checker(f, table, skip).check()
        except m.Rejected as e: return f"{e} in {f.name}"
        table[f.name] = f
    return None
def run(fs, mainf):
    table = {f.name: f for f in [*fs, mainf]}
    for seed in range(40):
        try: m.Runner(table, random.Random(seed)).call(mainf, [])
        except m.Dangling as e: return str(e)
    return "ok"
for name, (part, fs, mainf) in attack.items():
    print(f"{name:40} without the part: {check(fs, mainf, (part,)) or 'accepted':12} run: {run(fs, mainf):36} fixed: {check(fs, mainf, ()) or 'ACCEPTED'}")
print()
for name, (fs, mainf) in safe.items():
    print(f"{name:45} fixed: {check(fs, mainf, ()) or 'accepted':24} run: {run(fs, mainf)}")

"""A model of the lifetime rule of design B in docs/proposals/api/allocation/allocator-options.md.

It is not the Nex checker and it proves nothing. It makes random small programs, keeps the functions
that the rule accepts, runs them, and stops at the first use of an arena that has ended or was reset.
Each mutant leaves one part of the rule out. A mutant that is never caught means that the model
cannot see that part, so its silence about the whole rule says little there.

Values are handles (Allocator, Copy) and owners (a Vec whose elements are owners). Statements: make an
arena, take its handle, make an owner, ask an owner for its handle, push, pop, assign, end a value,
reset, open a scope, branch, loop, call. Not modelled: views, threads, structs, traps and errors.

Usage: python allocator_rule_model.py [programs per mode] [seed] [whole]
With `whole`, only the complete rule runs.
"""

import random
import sys
from dataclasses import dataclass, field

HANDLE, OWNER = "handle", "owner"
MAYBE = "?"


@dataclass
class Param:
    name: str
    mode: str  # read, edit or take. A handle is always read
    type: str
    gets: frozenset = frozenset()  # the parameters named after `from` on an edit parameter


@dataclass
class Function:
    name: str
    params: list
    result: str | None
    named: frozenset  # the origin of the result, written or inferred
    body: list = field(default_factory=list)


class Rejected(Exception):
    pass


class Dangling(Exception):
    pass


# ---- the rule ------------------------------------------------------------------------------------


def moves_owners(p):
    return p.type == OWNER and p.mode in ("take", "edit")


class Checker:
    """State: for each variable that may hold a value, the set of sources that it is tied to.

    MAYBE in the set means that some path has moved the value. It cannot be used, but it may still be
    cleaned up at the end of its scope, so it still counts when an arena ends.
    """

    def __init__(self, function, functions, skip):
        self.f, self.functions, self.skip = function, functions, skip
        self.types = {p.name: p.type for p in function.params}
        self.params = {p.name: p for p in function.params}

    def check(self):
        ties = {p.name: frozenset([p.name]) for p in self.f.params}
        order = [p.name for p in self.f.params]
        self.block(self.f.body, ties, order)
        self.leave(ties)

    def leave(self, ties):
        """What an edit parameter holds at the exit must be allowed by the signature."""
        for p in self.f.params:
            if p.mode != "edit" or "exit" in self.skip:
                continue
            allowed = {p.name} | {q.name for q in self.f.params if moves_owners(q)} | p.gets
            if p.name not in ties or not ties[p.name] <= allowed:
                raise Rejected("NX0205")

    def use(self, ties, name):
        if name not in ties or MAYBE in ties[name]:
            raise Rejected("NX0203")
        return ties[name]

    def end_arena(self, ties, arena, code):
        """Nothing tied to an arena may be alive when the arena ends or is reset."""
        for name in list(ties):
            if arena in ties[name]:
                if self.types[name] == OWNER and "cleanup" not in self.skip:
                    raise Rejected(code)
                if self.types[name] == HANDLE:
                    del ties[name]  # any later use is an error

    def block(self, body, ties, order):
        start = len(order)
        for s in body:
            self.statement(s, ties, order)
        # Cleanup, in the reverse of the order of initialization.
        for name in reversed(order[start:]):
            if self.types[name] == "arena":
                self.end_arena(ties, name, "NX0202")
            ties.pop(name, None)
        del order[start:]

    def declare(self, ties, order, name, type_, value):
        self.types[name] = type_
        ties[name] = value
        order.append(name)

    def statement(self, s, ties, order):
        match s:
            case ("arena", name):
                self.declare(ties, order, name, "arena", frozenset())
            case ("handle_of", name, arena):
                self.declare(ties, order, name, HANDLE, frozenset([arena]))
            case ("heap", name):
                self.declare(ties, order, name, HANDLE, frozenset())
            case ("new", name, handle):
                self.declare(ties, order, name, OWNER, self.use(ties, handle))
            case ("ask", name, owner):
                self.declare(ties, order, name, HANDLE, self.use(ties, owner))
            case ("push", into, value):
                moved = self.use(ties, value)
                del ties[value]
                self.use(ties, into)
                if "push" not in self.skip:
                    ties[into] |= moved
            case ("pop", name, owner):
                self.declare(ties, order, name, OWNER, self.use(ties, owner))
            case ("assign", into, value):
                moved = self.use(ties, value)
                self.use(ties, into)
                del ties[value]
                ties[into] = moved
            case ("end", name):
                self.use(ties, name)
                del ties[name]
            case ("reset", arena):
                self.end_arena(ties, arena, "NX0201")
            case ("scope", body):
                self.block(body, ties, order)
            case ("if", yes, no):
                other = dict(ties)
                self.block(yes, ties, order)
                self.block(no, other, order)
                self.join(ties, other)
            case ("loop", body):
                while True:
                    again = dict(ties)
                    self.block(body, again, order)
                    before = dict(ties)
                    self.join(ties, again)
                    if ties == before:
                        break
            case ("call", name, callee, args):
                self.call(ties, order, name, self.functions[callee], args)
            case ("return", value):
                ties_of = self.use(ties, value)
                if any(self.types[t] == "arena" for t in ties_of):
                    raise Rejected("NX0202")
                allowed = {p.name for p in self.f.params if moves_owners(p)} | self.f.named
                if not ties_of <= allowed and "return" not in self.skip:
                    raise Rejected("NX0205")

    def join(self, ties, other):
        for name in list(ties | other):
            if name in ties and name in other:
                ties[name] |= other[name]
            elif "maybe" in self.skip:
                ties.pop(name, None)
            else:
                ties[name] = ties.get(name, other.get(name)) | {MAYBE}

    def call(self, ties, order, name, callee, args):
        given = {p.name: self.use(ties, a) for p, a in zip(callee.params, args)}
        moved = frozenset().union(
            *(given[p.name] for p in callee.params if moves_owners(p) and "moves" not in self.skip)
        )
        for p, a in zip(callee.params, args):
            if p.mode == "take":
                del ties[a]
            elif p.mode == "edit" and "edit" not in self.skip:
                ties[a] = ties[a] | moved | frozenset().union(*(given[g] for g in p.gets))
        if callee.result:
            named = () if "named" in self.skip else callee.named
            origin = moved | frozenset().union(*(given[g] for g in named))
            self.declare(ties, order, name, callee.result, origin)


# ---- running a program ---------------------------------------------------------------------------


class Arena:
    def __init__(self):
        self.alive, self.epoch = True, 0


HEAP = Arena()


class Owner:
    def __init__(self, arena):
        touch(arena)
        self.arena, self.epoch, self.items = arena, arena.epoch, []

    def touch(self):
        touch(self.arena)
        if self.epoch != self.arena.epoch:
            raise Dangling("block released by reset")

    def clean(self):
        self.touch()
        for item in reversed(self.items):
            item.clean()
        self.items = []


def touch(arena):
    if not arena.alive:
        raise Dangling("arena has ended")


class Runner:
    def __init__(self, functions, rng):
        self.functions, self.rng, self.steps = functions, rng, 0

    def call(self, function, args):
        """Returns the result and the final values of the parameters."""
        env = {p.name: a for p, a in zip(function.params, args)}
        out = []
        self.block(function.body, env, out)
        for p in reversed(function.params):
            if p.mode == "take" and p.name in env:
                env.pop(p.name).clean()
        return (out[0] if out else None), env

    def block(self, body, env, out):
        made = []
        for s in body:
            self.statement(s, env, out, made)
        for name in reversed(made):
            value = env.pop(name, None)
            if isinstance(value, Owner):
                value.clean()
            elif isinstance(value, Arena) and name.startswith("a"):
                value.alive = False

    def statement(self, s, env, out, made):
        self.steps += 1
        if self.steps > 4000:
            return
        match s:
            case ("arena", name):
                env[name] = Arena()
            case ("handle_of", name, arena):
                env[name] = env[arena]
            case ("heap", name):
                env[name] = HEAP
            case ("new", name, handle):
                env[name] = Owner(env[handle])
            case ("ask", name, owner):
                env[name] = env[owner].arena
            case ("push", into, value):
                env[into].touch()
                env[into].items.append(env.pop(value))
            case ("pop", name, owner):
                env[owner].touch()
                items = env[owner].items
                env[name] = items.pop() if items else Owner(HEAP)
            case ("assign", into, value):
                old, env[into] = env[into], env.pop(value)
                old.clean()
            case ("end", name):
                value = env.pop(name)
                if isinstance(value, Owner):
                    value.clean()
            case ("reset", arena):
                env[arena].epoch += 1
            case ("scope", body):
                self.block(body, env, out)
            case ("if", yes, no):
                self.block(yes if self.rng.random() < 0.5 else no, env, out)
            case ("loop", body):
                for _ in range(self.rng.randrange(3)):
                    self.block(body, env, out)
            case ("call", name, callee, args):
                target = self.functions[callee]
                result, final = self.call(target, [env[a] for a in args])
                for p, a in zip(target.params, args):
                    if p.mode == "take":
                        env.pop(a, None)
                    elif p.mode == "edit":
                        env[a] = final[p.name]
                if target.result:
                    env[name] = result
            case ("return", value):
                out.append(env.pop(value))
        if s[0] in ("arena", "handle_of", "heap", "new", "ask", "pop", "call") and s[1] in env:
            made.append(s[1])


# ---- making programs -----------------------------------------------------------------------------


class Maker:
    def __init__(self, rng, functions):
        self.rng, self.functions, self.count = rng, functions, 0

    def fresh(self, letter):
        self.count += 1
        return f"{letter}{self.count}"

    def function(self, name):
        rng = self.rng
        params = []
        for i in range(rng.randrange(1, 4) if name != "main" else 0):
            type_ = rng.choice([HANDLE, OWNER, OWNER])
            mode = "read" if type_ == HANDLE else rng.choice(["read", "edit", "edit", "take"])
            params.append(Param(f"p{i}", mode, type_))
        readable = [p.name for p in params if not moves_owners(p)]
        for p in params:
            if p.mode == "edit" and rng.random() < 0.3:
                p.gets = frozenset(n for n in readable if rng.random() < 0.6)
        result = rng.choice([None, HANDLE, OWNER, OWNER]) if name != "main" else None
        handles = [p.name for p in params if p.type == HANDLE]
        named = frozenset()
        if result:
            # One handle parameter is inferred. With more, or for a read owner, a name is written.
            named = frozenset(handles if len(handles) == 1 else [])
            if readable and rng.random() < 0.5:
                named = frozenset(rng.sample(readable, 1))
        f = Function(name, params, result, named)
        visible = {p.name: (p.type, p.mode) for p in params}
        f.body = self.body(visible, 2, rng.randrange(12, 28) if name == "main" else rng.randrange(3, 9))
        if result:
            values = [n for n, (t, m) in visible.items() if t == result and m in ("own", "take")]
            if not values:
                return None
            f.body.append(("return", rng.choice(values)))
        return f

    def body(self, visible, depth, length):
        out = []
        for _ in range(length):
            s = self.statement(visible, depth)
            if s:
                out.append(s)
        return out

    def statement(self, visible, depth):
        rng = self.rng

        def pick(type_, *modes):
            names = [n for n, (t, m) in visible.items() if t == type_ and (not modes or m in modes)]
            return rng.choice(names) if names else None

        def move(name):
            if name:
                del visible[name]
            return name

        def nested(length):
            inner, out = dict(visible), []
            if rng.random() < 0.6:  # most mistakes need an arena that ends before something else
                arena, handle = self.fresh("a"), self.fresh("h")
                inner |= {arena: ("arena", "own"), handle: (HANDLE, "own")}
                out = [("arena", arena), ("handle_of", handle, arena)]
            out += self.body(inner, depth - 1, length)
            for name in [n for n in visible if n not in inner]:
                del visible[name]
            return out

        def add(name, type_, mode="own"):
            visible[name] = (type_, mode)
            return name

        kind = rng.choice(
            "arena handle_of handle_of heap new new new ask push push pop pop assign assign end reset "
            "scope scope if loop call call call call".split()
        )
        match kind:
            case "arena":
                return ("arena", add(self.fresh("a"), "arena"))
            case "handle_of" | "reset":
                arena = pick("arena")
                if arena and kind == "reset":
                    return ("reset", arena)
                return arena and ("handle_of", add(self.fresh("h"), HANDLE), arena)
            case "heap":
                return ("heap", add(self.fresh("h"), HANDLE))
            case "new":
                handle = pick(HANDLE)
                return handle and ("new", add(self.fresh("v"), OWNER), handle)
            case "ask":
                owner = pick(OWNER)
                return owner and ("ask", add(self.fresh("h"), HANDLE), owner)
            case "push" | "assign":
                into, value = pick(OWNER, "own", "take", "edit"), pick(OWNER, "own", "take")
                if not into or not value or into == value:
                    return None
                return (kind, into, move(value))
            case "pop":
                owner = pick(OWNER, "own", "take", "edit")
                return owner and ("pop", add(self.fresh("v"), OWNER), owner)
            case "end":
                value = pick(OWNER, "own", "take")
                return value and ("end", move(value))
            case "scope" | "loop" if depth:
                return (kind, nested(rng.randrange(1, 7)))
            case "if" if depth:
                return ("if", nested(rng.randrange(0, 4)), nested(rng.randrange(0, 4)))
            case "call" if self.functions:
                callee = rng.choice(list(self.functions.values()))
                args = []
                for p in callee.params:
                    modes = {"take": ("own", "take"), "edit": ("own", "take", "edit"), "read": ()}
                    a = pick(p.type, *modes[p.mode])
                    if a is None or a in args:
                        return None
                    args.append(a)
                for p, a in zip(callee.params, args):
                    if p.mode == "take":
                        move(a)
                name = self.fresh("r")
                if callee.result:
                    add(name, callee.result)
                return ("call", name, callee.name, args)
        return None


def trial(rng, skip):
    """One program of accepted functions. Returns whether it ran, and how often the rule said no."""
    functions, refused = {}, 0
    for name in ("f", "g", "k", "main"):
        for _ in range(60):
            f = Maker(rng, functions).function(name)
            if f is None:
                continue
            try:
                Checker(f, functions, skip).check()
            except Rejected:
                refused += 1
                continue
            functions[name] = f
            break
    if "main" not in functions:
        return functions, False, refused
    for _ in range(6):
        Runner(functions, rng).call(functions["main"], [])
    return functions, True, refused


MUTANTS = {
    "whole rule": (),
    "a value moved on one path counts as moved": ("maybe",),
    "no check of cleanup when an arena ends": ("cleanup",),
    "push does not pass ties on": ("push",),
    "result ignores the named origin": ("named",),
    "calls ignore take and edit owners": ("moves",),
    "calls leave edit arguments as they were": ("edit",),
    "return may break the origin": ("return",),
    "edit parameters are not checked at the exit": ("exit",),
}


def main():
    count = int(sys.argv[1]) if len(sys.argv) > 1 else 20000
    seed = int(sys.argv[2]) if len(sys.argv) > 2 else 1
    print("mode,programs run,functions refused,programs that used a dead arena")
    for label, skip in MUTANTS.items():
        if len(sys.argv) > 3 and skip:
            break
        rng = random.Random(seed)
        ran = refused = bad = 0
        for _ in range(count):
            try:
                functions, ok, no = trial(rng, skip)
                ran += ok
                refused += no
            except Dangling as e:
                ran += 1
                bad += 1
                if not skip:
                    print("UNSOUND", e)
                    raise
        print(f"{label},{ran},{refused},{bad}")


if __name__ == "__main__":
    main()

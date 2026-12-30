"""Extension of bench/buffer/allocator_rule_model.py for the attack on design B. A model, not a proof.

New against the original: arena parameters (read, edit, take), arenas that move, are replaced and are
nested, a struct that owns an arena and an owner (doc), writes through a loan (with_edit), replace,
early exits (`?`), a function-typed parameter that keeps what it gets (sink), values reachable through
two handles (shared), pending temporaries of one statement, and providers that are temporaries.

Sources: 'p' = what parameter p held at entry. 'x#' = the provider storage inside x itself.
Usage: python -I model2.py [programs] [seed] [comma separated parts to leave out, or 'all']
"""
import random, sys
from dataclasses import dataclass, field

HANDLE, OWNER, ARENA, DOC, SINK, SHARED = "handle", "owner", "arena", "doc", "sink", "shared"
BOOK = "book"  # struct { arena: Unique<Arena>, nodes: Vec<..> from arena }
PROVIDERS = (ARENA, DOC, BOOK)
CLEANUP = (OWNER, ARENA, DOC, BOOK, SHARED)
MAYBE = "?"
NONE = frozenset()


@dataclass
class Param:
    name: str
    mode: str
    type: str
    gets: frozenset | None = None  # None: no clause. Otherwise the clause is the whole list


@dataclass
class Function:
    name: str
    params: list
    result: str | None
    named: frozenset | None
    body: list = field(default_factory=list)
    throws: bool = False


class Rejected(Exception):
    pass


class Dangling(Exception):
    pass


class Early(Exception):
    pass


def place(x):
    return x + "#"


class Checker:
    def __init__(self, f, functions, skip):
        self.f, self.functions, self.skip = f, functions, skip
        self.types = {p.name: p.type for p in f.params}
        self.alias = {}

    def flows(self, p):
        if p.type == SINK:
            return "sink" not in self.skip
        return p.type != HANDLE and p.mode in ("take", "edit")

    def allowed(self, names, result=False):
        """Without a clause: what take and edit arguments held, and for a result the only handle.
        With one: exactly what it names. Only a name lets a parameter's own storage through."""
        if names is None:
            out = {p.name for p in self.f.params if self.flows(p)}
            handles = [p.name for p in self.f.params if p.type == HANDLE]
            if result and len(handles) == 1:
                out.add(handles[0])
        else:
            out = set()
            for n in names:
                out |= {n, place(n)}
        for p in self.f.params:
            if "self" in self.skip and p.type in PROVIDERS and self.flows(p):
                out.add(place(p.name))  # the text does not tell "p held it" from "it is p"
            if p.mode == "take":
                if "self" not in self.skip:
                    out.discard(place(p.name))
        return out

    def check(self):
        ties = {p.name: frozenset([p.name]) for p in self.f.params}
        order = [p.name for p in self.f.params]
        self.returned = False
        self.block(self.f.body, ties, order)
        self.finish(ties, [p.name for p in self.f.params])

    def finish(self, ties, order):
        """Every exit: cleanup in reverse order, then what the edit parameters hold."""
        modes = {p.name: p.mode for p in self.f.params}
        for name in reversed(order):
            if modes.get(name) in ("read", "edit"):
                continue
            if self.types[name] in PROVIDERS and name in ties:
                self.end(ties, name, "NX0202")
            ties.pop(name, None)
        for p in self.f.params:
            if p.mode != "edit" or p.type == HANDLE:
                continue
            if p.type == SINK and "sink" in self.skip:
                continue
            if p.name not in ties or not ties[p.name] <= self.allowed(p.gets) | {p.name}:
                raise Rejected("NX0205")

    def early(self, ties, order):
        if "early" not in self.skip:
            self.finish(dict(ties), list(order))

    def use(self, ties, name):
        if name not in ties or MAYBE in ties[name]:
            raise Rejected("NX0203")
        return ties[name]

    def end(self, ties, provider, code, pending=NONE):
        """The provider in this variable ends, moves or is edited."""
        source = place(provider)
        if source in pending:
            raise Rejected("NX0204")
        for name in list(ties):
            if source in ties[name]:
                if self.types[name] in CLEANUP or self.types[name] == SINK:
                    if "cleanup" not in self.skip:
                        raise Rejected(code)
                else:
                    del ties[name]

    def gain(self, ties, into, more):
        ties[into] = ties[into] | more
        if "alias" not in self.skip:
            root = self.alias.get(into)
            while root:
                ties[root] = ties[root] | more
                root = self.alias.get(root)

    def set(self, ties, into, value):
        ties[into] = value
        if "alias" not in self.skip:
            root = self.alias.get(into)
            while root:
                ties[root] = ties[root] | value
                root = self.alias.get(root)

    def block(self, body, ties, order):
        start = len(order)
        for s in body:
            self.statement(s, ties, order)
        for name in reversed(order[start:]):
            if self.types[name] in PROVIDERS and name in ties:
                self.end(ties, name, "NX0202")
            ties.pop(name, None)
        del order[start:]

    def declare(self, ties, order, name, type_, value):
        self.types[name] = type_
        ties[name] = value
        order.append(name)

    def of(self, ties, provider):
        held = self.use(ties, provider)
        return (held if "nested" not in self.skip else NONE) | {place(provider)}

    def statement(self, s, ties, order):
        match s:
            case ("arena", name):
                self.declare(ties, order, name, ARENA, NONE)
            case ("arena_in", name, handle):
                self.declare(ties, order, name, ARENA, self.use(ties, handle))
            case ("doc", name, value):
                moved = self.use(ties, value)
                del ties[value]
                self.declare(ties, order, name, DOC, moved)
            case ("book", name):
                self.declare(ties, order, name, BOOK, NONE)
            case ("handle_of", name, provider):
                self.declare(ties, order, name, HANDLE, self.of(ties, provider))
            case ("heap", name):
                self.declare(ties, order, name, HANDLE, NONE)
            case ("new", name, handle):
                self.declare(ties, order, name, OWNER, self.use(ties, handle))
            case ("temp", name):  # Vec.new_in(Arena.new(heap).allocator())
                if "temp" not in self.skip:
                    raise Rejected("NX0202")
                self.declare(ties, order, name, OWNER, NONE)
            case ("ask", name, owner):
                self.declare(ties, order, name, HANDLE, self.use(ties, owner))
            case ("push", into, value):
                moved = self.use(ties, value)
                del ties[value]
                self.use(ties, into)
                self.gain(ties, into, moved)
            case ("pop", name, owner):
                self.declare(ties, order, name, OWNER, self.use(ties, owner))
            case ("assign", into, value):
                moved = self.use(ties, value)
                self.use(ties, into)
                del ties[value]
                self.set(ties, into, moved)
            case ("replace", name, into, value):
                moved, old = self.use(ties, value), self.use(ties, into)
                del ties[value]
                self.gain(ties, into, moved)
                self.declare(ties, order, name, OWNER, old)
            case ("swap_nodes", name, doc, value):  # replace(edit doc.nodes, value)
                moved, old = self.use(ties, value), self.use(ties, doc)
                del ties[value]
                if self.types[doc] == BOOK:  # the field says `from arena`, so its own tie is not recorded
                    moved -= {place(doc)}
                    if "bookout" not in self.skip:
                        old |= {place(doc)}
                ties[doc] = ties[doc] | moved
                self.declare(ties, order, name, OWNER, old)
            case ("end", name):
                self.use(ties, name)
                if self.types[name] in PROVIDERS:
                    self.end(ties, name, "NX0203")
                del ties[name]
            case ("move", name, old):
                held = self.use(ties, old)
                self.end(ties, old, "NX0203")
                del ties[old]
                self.declare(ties, order, name, self.types[old], held)
            case ("reset", provider):
                self.use(ties, provider)
                if self.types[provider] == BOOK and "bookreset" not in self.skip:
                    raise Rejected("NX0201")
                self.end(ties, provider, "NX0201")
            case ("renew", arena, handle):  # arena = Arena.new(handle)
                held = self.use(ties, handle)
                self.use(ties, arena)
                if "renew" not in self.skip:
                    self.end(ties, arena, "NX0201", held)
                ties[arena] = held
            case ("pend", handle, provider):  # f(Vec.new_in(handle), reset(edit provider))
                held = self.use(ties, handle)
                self.use(ties, provider)
                if self.types[provider] == BOOK:
                    raise Rejected("NX0201")
                self.end(ties, provider, "NX0201", held if "pending" not in self.skip else NONE)
            case ("shared", name):
                self.declare(ties, order, name, SHARED, NONE)
            case ("share", name, other):
                self.declare(ties, order, name, SHARED, self.use(ties, other))
            case ("put", shared, value):
                moved = self.use(ties, value)
                self.use(ties, shared)
                del ties[value]
                if "shared" in self.skip:
                    ties[shared] = ties[shared] | moved
                elif moved:
                    raise Rejected("NX0202")
            case ("invoke", sink, value):
                moved = self.use(ties, value)
                self.use(ties, sink)
                del ties[value]
                if "sink" not in self.skip:
                    ties[sink] = ties[sink] | moved
            case ("with_edit", name, owner, body):
                held = self.use(ties, owner)
                self.types[name] = OWNER
                self.alias[name] = owner
                hidden = dict(ties)
                hidden[name] = held
                # the owner keeps its ties (it is still cleaned up later) but the maker does not name it
                self.block(body, hidden, order)
                hidden.pop(name, None)
                ties.clear()
                ties.update(hidden)
                del self.alias[name]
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
            case ("early",):
                self.early(ties, order)
            case ("call", name, callee, args):
                self.call(ties, order, name, self.functions[callee], args)
            case ("return", value):
                held = self.use(ties, value)
                if self.types[value] in PROVIDERS:
                    self.end(ties, value, "NX0203")
                del ties[value]
                if not held <= self.allowed(self.f.named, True):
                    raise Rejected("NX0205 or NX0202")

    def join(self, ties, other):
        for name in list(ties | other):
            if name in ties and name in other:
                ties[name] |= other[name]
            else:
                ties[name] = ties.get(name, other.get(name)) | {MAYBE}

    def call(self, ties, order, name, callee, args):
        pairs = list(zip(callee.params, args))
        given = {p.name: self.use(ties, a) for p, a in pairs}
        moved = frozenset().union(*(given[p.name] for p in callee.params if self.flows(p)))

        def origin(n):
            p, a = next((p, a) for p, a in pairs if p.name == n)
            return given[n] | ({place(a)} if self.types[a] in PROVIDERS and p.mode != "take" else NONE)

        def gained(names, result=False):
            if names is not None:
                return frozenset().union(*(origin(g) for g in names))
            handles = [p.name for p in callee.params if p.type == HANDLE]
            return moved | (given[handles[0]] if result and len(handles) == 1 else NONE)

        for p, a in pairs:
            if p.mode == "take":
                del ties[a]
        for p, a in pairs:
            if p.type in PROVIDERS and p.mode in ("edit", "take"):
                others = frozenset().union(*(given[q.name] for q, _ in pairs))
                self.end(ties, a, "NX0201", others if "incall" not in self.skip else NONE)
        for p, a in pairs:
            if p.mode == "edit" and (p.type != SINK or "sink" not in self.skip):
                self.gain(ties, a, gained(p.gets))
        if callee.throws:
            self.early(ties, order)
        if callee.result:
            self.declare(ties, order, name, callee.result, gained(callee.named, True))


# ---- running


class Arena:
    def __init__(self, parent=None):
        self.alive, self.epoch, self.parent = True, 0, parent
        if parent:
            touch(parent)
            self.parent_epoch = parent.epoch

    def moved(self):
        new = Arena.__new__(Arena)
        new.alive, new.epoch, new.parent = True, self.epoch, self.parent
        if self.parent:
            new.parent_epoch = self.parent_epoch
        self.alive = False
        return new

    def clean(self):
        touch(self)
        self.alive = False


def touch(arena):
    if not arena.alive:
        raise Dangling("arena has ended or moved")
    if arena.parent:
        touch(arena.parent)
        if arena.parent.epoch != arena.parent_epoch:
            raise Dangling("chunk released by reset of the parent")


HEAP = Arena()


class Handle:
    def __init__(self, arena):
        self.arena = arena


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


class Doc:
    def __init__(self, nodes, arena=None):
        self.arena, self.nodes = arena or Arena(), nodes

    def moved(self):
        return Doc(self.nodes, self.arena.moved())

    def clean(self):  # the arena is declared first, so it ends last
        self.nodes.clean()
        self.arena.clean()


class Book(Doc):
    def __init__(self, nodes=None, arena=None):
        self.arena = arena or Arena()
        self.nodes = nodes or Owner(self.arena)

    def moved(self):  # the arena is behind a Unique, so its address stays
        return Book(self.nodes, self.arena)


class Cell:
    def __init__(self):
        self.refs, self.items = 1, []

    def clean(self):
        self.refs -= 1
        if not self.refs:
            for i in reversed(self.items):
                i.clean()


def arena_of(x):
    return x.arena if isinstance(x, Doc) else x


class Runner:
    def __init__(self, functions, rng):
        self.functions, self.rng, self.steps = functions, rng, 0

    def call(self, f, args):
        env = {p.name: (a.moved() if p.mode == "take" and p.type in PROVIDERS else a)
               for p, a in zip(f.params, args)}
        out, failed = [], False
        try:
            self.block(f.body, env, out)
        except Early:
            failed = True
        for p in reversed(f.params):
            if p.mode == "take" and p.name in env:
                env.pop(p.name).clean()
        return (out[0] if out else None), env, failed

    def block(self, body, env, out):
        made, failed = [], False
        for s in body:
            try:
                self.statement(s, env, out, made)
            except Early:
                failed = True
                break
        for name in reversed(made):
            value = env.pop(name, None)
            if value is not None and not isinstance(value, Handle):
                value.clean()
        if failed:
            raise Early

    def statement(self, s, env, out, made):
        self.steps += 1
        if self.steps > 4000:
            return
        kind = None
        match s:
            case ("arena", name):
                env[name], kind = Arena(), ARENA
            case ("arena_in", name, handle):
                env[name], kind = Arena(env[handle].arena), ARENA
            case ("doc", name, value):
                env[name], kind = Doc(env.pop(value)), DOC
            case ("book", name):
                env[name], kind = Book(), BOOK
            case ("handle_of", name, provider):
                env[name], kind = Handle(arena_of(env[provider])), HANDLE
            case ("heap", name):
                env[name], kind = Handle(HEAP), HANDLE
            case ("new", name, handle):
                env[name], kind = Owner(env[handle].arena), OWNER
            case ("temp", name):
                a = Arena()
                env[name], kind = Owner(a), OWNER
                a.alive = False
            case ("ask", name, owner):
                env[name], kind = Handle(env[owner].arena), HANDLE
            case ("push", into, value) | ("invoke", into, value):
                env[into].touch()
                env[into].items.append(env.pop(value))
            case ("pop", name, owner):
                env[owner].touch()
                items = env[owner].items
                env[name], kind = (items.pop() if items else Owner(HEAP)), OWNER
            case ("assign", into, value):
                old, env[into] = env[into], env.pop(value)
                old.clean()
            case ("replace", name, into, value):
                env[name], env[into], kind = env[into], env.pop(value), OWNER
            case ("swap_nodes", name, doc, value):
                env[name], env[doc].nodes, kind = env[doc].nodes, env.pop(value), OWNER
            case ("end", name):
                value = env.pop(name)
                (value.moved() if isinstance(value, (Arena, Doc)) else value).clean()
            case ("move", name, old):
                kind = ARENA
                env[name] = env.pop(old).moved()
            case ("reset", provider):
                a = arena_of(env[provider])
                touch(a)
                a.epoch += 1
            case ("renew", arena, handle):
                fresh = Arena(env[handle].arena)
                old = env[arena]
                touch(old)
                # the same storage gets a new state: old handles see a new arena, old blocks are gone
                old.epoch += 1
                old.parent = fresh.parent
                if fresh.parent:
                    old.parent_epoch = fresh.parent_epoch
            case ("pend", handle, provider):
                o = Owner(env[handle].arena)
                arena_of(env[provider]).epoch += 1
                o.clean()
            case ("shared", name):
                env[name], kind = Cell(), SHARED
            case ("share", name, other):
                env[name], kind = env[other], SHARED
                env[other].refs += 1
            case ("put", shared, value):
                env[shared].items.append(env.pop(value))
            case ("with_edit", name, owner, body):
                env[name] = env.pop(owner)
                try:
                    self.block(body, env, out)
                finally:
                    env[owner] = env.pop(name)
            case ("scope", body):
                self.block(body, env, out)
            case ("if", yes, no):
                self.block(yes if self.rng.random() < 0.5 else no, env, out)
            case ("loop", body):
                for _ in range(self.rng.randrange(3)):
                    self.block(body, env, out)
            case ("early",):
                if self.rng.random() < 0.3:
                    raise Early
            case ("call", name, callee, args):
                target = self.functions[callee]
                values = [env[a] for a in args]
                for p, a in zip(target.params, args):
                    if p.mode == "take":
                        env.pop(a)
                result, final, failed = self.call(target, values)
                for p, a in zip(target.params, args):
                    if p.mode == "edit" and p.type != HANDLE:
                        env[a] = final[p.name]
                if failed:
                    raise Early
                if target.result:
                    env[name], kind = result, target.result
            case ("return", value):
                v = env.pop(value)
                out.append(v.moved() if isinstance(v, (Doc, Arena)) else v)
        if kind:
            made.append(s[1])


# ---- making programs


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
            t = rng.choice([HANDLE, OWNER, OWNER, ARENA, ARENA, DOC, BOOK, SINK])
            mode = {HANDLE: "read", SINK: "edit"}.get(t) or rng.choice(["read", "edit", "edit", "take"])
            params.append(Param(f"p{i}", mode, t))
        nameable = [p.name for p in params]
        for p in params:
            if p.mode == "edit" and p.type != SINK and rng.random() < 0.3:
                p.gets = frozenset(n for n in nameable if n != p.name and rng.random() < 0.5)
        result = rng.choice([None, HANDLE, OWNER, OWNER, ARENA, DOC, BOOK]) if name != "main" else None
        named = None
        if result and nameable and rng.random() < 0.5:
            named = frozenset(rng.sample(nameable, rng.randrange(1, len(nameable) + 1)))
        f = Function(name, params, result, named)
        visible = {p.name: (p.type, p.mode) for p in params}
        self.throws = False
        f.body = self.body(visible, 2, rng.randrange(12, 28) if name == "main" else rng.randrange(3, 9))
        f.throws = self.throws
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

        def pick(types, *modes):
            types = types if isinstance(types, tuple) else (types,)
            names = [n for n, (t, m) in visible.items() if t in types and (not modes or m in modes)]
            return rng.choice(names) if names else None

        def move(name):
            if name:
                del visible[name]
            return name

        def nested(length, extra=None, arena=0.6):
            inner, out = dict(visible), []
            if extra:
                inner |= extra
            if rng.random() < arena:
                a, h = self.fresh("a"), self.fresh("h")
                inner |= {a: (ARENA, "own"), h: (HANDLE, "own")}
                out = [("arena", a), ("handle_of", h, a)]
            out += self.body(inner, depth - 1, length)
            for name in [n for n in visible if n not in inner]:
                del visible[name]
            return out

        def add(name, type_, mode="own"):
            visible[name] = (type_, mode)
            return name

        ME, OWN = ("own", "take", "edit"), ("own", "take")
        kind = rng.choice(
            "arena arena_in doc book handle_of handle_of handle_of heap new new new new ask push push pop "
            "assign assign replace swap_nodes swap_nodes end move reset renew pend shared share put put "
            "invoke invoke with_edit with_edit scope scope if loop early temp call call call call call".split()
        )
        match kind:
            case "arena":
                return (kind, add(self.fresh("a"), ARENA))
            case "arena_in":
                h = pick(HANDLE)
                return h and (kind, add(self.fresh("a"), ARENA), h)
            case "doc":
                v = pick(OWNER, *OWN)
                return v and (kind, add(self.fresh("d"), DOC), move(v))
            case "book":
                return (kind, add(self.fresh("b"), BOOK))
            case "handle_of":
                p = pick(PROVIDERS)
                return p and (kind, add(self.fresh("h"), HANDLE), p)
            case "heap":
                return (kind, add(self.fresh("h"), HANDLE))
            case "new":
                h = pick(HANDLE)
                return h and (kind, add(self.fresh("v"), OWNER), h)
            case "temp":
                return (kind, add(self.fresh("v"), OWNER)) if rng.random() < 0.2 else None
            case "ask":
                o = pick(OWNER)
                return o and (kind, add(self.fresh("h"), HANDLE), o)
            case "push" | "assign":
                into, value = pick(OWNER, *ME), pick(OWNER, *OWN)
                if not into or not value or into == value:
                    return None
                return (kind, into, move(value))
            case "replace":
                into, value = pick(OWNER, *ME), pick(OWNER, *OWN)
                if not into or not value or into == value:
                    return None
                move(value)
                return (kind, add(self.fresh("v"), OWNER), into, value)
            case "swap_nodes":
                d, value = pick((DOC, BOOK), *ME), pick(OWNER, *OWN)
                if not d or not value:
                    return None
                move(value)
                return (kind, add(self.fresh("v"), OWNER), d, value)
            case "pop":
                o = pick(OWNER, *ME)
                return o and (kind, add(self.fresh("v"), OWNER), o)
            case "end":
                v = pick((OWNER, ARENA, DOC, BOOK), *OWN)
                return v and (kind, move(v))
            case "move":
                v = pick(PROVIDERS, *OWN)
                if not v:
                    return None
                t = visible[v][0]
                move(v)
                return (kind, add(self.fresh("m"), t), v)
            case "reset":
                p = pick(PROVIDERS, *ME)
                return p and (kind, p)
            case "renew":
                a, h = pick(ARENA, *ME), pick(HANDLE)
                return (kind, a, h) if a and h else None
            case "pend":
                h, p = pick(HANDLE), pick(PROVIDERS, *ME)
                return (kind, h, p) if h and p else None
            case "shared":
                return (kind, add(self.fresh("s"), SHARED))
            case "share":
                s = pick(SHARED)
                return s and (kind, add(self.fresh("s"), SHARED), s)
            case "put":
                s, v = pick(SHARED), pick(OWNER, *OWN)
                return (kind, s, move(v)) if s and v else None
            case "invoke":
                s, v = pick(SINK), pick(OWNER, *OWN)
                return (kind, s, move(v)) if s and v else None
            case "with_edit" if depth:
                o = pick(OWNER, *ME)
                if not o:
                    return None
                name, was = self.fresh("e"), visible.pop(o)
                body = nested(rng.randrange(1, 5), {name: (OWNER, "edit")}, 0.2)
                visible[o] = was
                return (kind, name, o, body)
            case "scope" | "loop" if depth:
                return (kind, nested(rng.randrange(1, 7)))
            case "if" if depth:
                return (kind, nested(rng.randrange(0, 4)), nested(rng.randrange(0, 4)))
            case "early":
                self.throws = True
                return (kind,)
            case "call" if self.functions:
                callee = rng.choice(list(self.functions.values()))
                args = []
                for p in callee.params:
                    if p.type == SINK:
                        a = pick(OWNER, *ME)
                    else:
                        a = pick(p.type, *{"take": OWN, "edit": ME, "read": ()}[p.mode])
                    if a is None or a in args:
                        return None
                    args.append(a)
                for p, a in zip(callee.params, args):
                    if p.mode == "take":
                        move(a)
                self.throws |= callee.throws
                name = self.fresh("r")
                if callee.result:
                    add(name, callee.result)
                return (kind, name, callee.name, args)
        return None


def trial(rng, skip, keep=None):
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
    if keep is not None:
        keep.append(functions)
    if "main" not in functions:
        return functions, False, refused
    for _ in range(6):
        try:
            Runner(functions, rng).call(functions["main"], [])
        except RecursionError:  # an arena whose memory comes from itself
            raise Dangling("an arena is its own parent") from None
    return functions, True, refused


PARTS = {
    "self": "a parameter that is a provider: what it held and itself are not told apart",
    "incall": "a tied value and its provider go into one call",
    "alias": "a write through a loan does not reach the owner that is lent",
    "sink": "a function-typed parameter is not an owner",
    "shared": "shared cells accept tied values",
    "early": "early exits are not checked",
    "pending": "an operand that waits is not a held value",
    "temp": "a provider that is a temporary is not a provider binding",
    "nested": "a handle is not tied to what its arena is tied to",
    "renew": "assigning an arena is not an edit",
    "bookreset": "a struct with a `from` field may reset its arena",
    "bookout": "a value taken out of a `from` field does not carry the tie",
    "cleanup": "cleanup of an owner is not a use (control)",
}


def run(label, skip, count, seed):
    rng = random.Random(seed)
    ran = refused = bad = 0
    for _ in range(count):
        kept = []
        try:
            _, ok, no = trial(rng, skip, kept)
            ran += ok
            refused += no
        except Dangling as e:
            ran += 1
            bad += 1
            if not skip:
                print("UNSOUND", e)
                for f in kept[0].values():
                    print(f)
                raise SystemExit(1)
    print(f"{label},{ran},{refused},{bad}", flush=True)


if __name__ == "__main__":
    count = int(sys.argv[1]) if len(sys.argv) > 1 else 5000
    seed = int(sys.argv[2]) if len(sys.argv) > 2 else 1
    print("mode,programs run,functions refused,programs that used a dead arena")
    if len(sys.argv) > 3 and sys.argv[3] != "all":
        run(sys.argv[3], tuple(sys.argv[3].split(",")), count, seed)
    else:
        run("fixed rule", (), count, seed)
        if len(sys.argv) > 3:
            for part in PARTS:
                run(PARTS[part], (part,), count, seed)

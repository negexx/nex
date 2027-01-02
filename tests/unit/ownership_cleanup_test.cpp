// The cleanup plan (reference, Cleanup order; slice 9 spec, IR-ORDER, IR-MOVED, IR-TEMP and
// IR-STORE). A graph is walked along one path as it would run: the walk holds each value by the
// name of what made it, drops what the plan says, and fails the test where a value is dropped
// twice, is lost, is dropped before one that was made after it, or is held where the plan says it
// is not. Each expected order is written from the reference by hand.
#include "accepted_programs.hpp"
#include "analysis/analysis.hpp"
#include "analysis/flow/flow.hpp"
#include "analysis/flow/graph.hpp"
#include "analysis/ownership/cleanup.hpp"
#include "analysis/ownership/ownership.hpp"
#include "analysis/ownership/walk.hpp"
#include "analysis_fixture.hpp"
#include "flow_fixture.hpp"
#include "frontend/diagnostic_list.hpp"
#include "frontend/syntax.hpp"
#include "names/resolution.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

namespace flow = nex::analysis::flow;
namespace ownership = nex::analysis::ownership;

using analysis_fixture::Typed;
using flow_fixture::Draft;
using flow_fixture::Lowered;
using ownership::Held;
using ownership::Point;

using Events = std::vector<std::string>;

constexpr std::string_view kHelpers{
    "import std.fs.{File, IoError}\n"
    "struct Two { x: File, y: File }\n"
    "enum Side { left, right }\n"
    "enum Fault { lost(File), other }\n"
    "fn one() -> File => one()\n"
    "fn two() -> File => two()\n"
    "fn three() -> File => three()\n"
    "fn held() -> Option<File> => held()\n"
    "fn other() -> Option<File> => other()\n"
    "fn open() -> File throws(IoError) { return File.open(\"a\")? }\n"
    "fn risky() -> File throws(Fault) { return one() }\n"
    "fn ready(file: File) -> bool => true\n"
    "fn touch(file: File) { }\n"
    "fn look(x: File, y: File) { }\n"
    "fn keep(take file: File) { }\n"
    "fn own(take x: File, take y: File) { }\n"
    "fn pass(take file: File) -> File => file\n"
    "fn pick(x: File, take y: File) -> File => y\n"};

// Runs a graph along the path that the outcomes choose, as trace of flow_fixture.hpp does.
class Walk {
public:
    Walk(const flow::Graph& graph, const nex::names::Resolution& resolution,
         ownership::CleanupTypes& types, const ownership::CleanupPlan& plan)
        : graph_{graph}, resolution_{resolution}, types_{types}, plan_{plan} {
        for (const flow::LocalId local : graph.parameters) {
            if (graph.locals[local.index].mode == nex::AccessMode::edit) {
                hold(local, std::string{graph.locals[local.index].name});
            }
        }
    }

    // "one" for a call of one, "~one" for the drop of what it made, "~one.err" where that is known
    // to be an error, and "return one" at the end. Once the outcomes are used up, on_false is
    // taken, which leaves a loop.
    [[nodiscard]] Events run(const std::vector<bool>& outcomes) {
        std::uint32_t at = 0;
        for (;;) {
            const flow::Block& block = graph_.get().blocks[at];
            Point point{.block = at, .at = 0};
            for (const flow::Instruction& instruction : block.instructions) {
                step(instruction, point);
                ++point.at;
            }
            EXPECT_TRUE(plan_.get().before(point).empty());
            if (const auto* jump = std::get_if<flow::Jump>(&block.terminator)) {
                at = jump->target.index;
            } else if (const auto* branch = std::get_if<flow::Branch>(&block.terminator)) {
                at = next(outcomes) ? branch->on_true.index : branch->on_false.index;
            } else if (const auto* test = std::get_if<flow::CaseTest>(&block.terminator)) {
                at = tested(*test, next(outcomes));
            } else {
                if (std::holds_alternative<flow::ReturnTerminator>(block.terminator)) {
                    finish();
                }
                return std::move(events_);
            }
        }
    }

    // How many outcomes the path asked for.
    [[nodiscard]] std::size_t asked() const noexcept { return asked_; }

private:
    [[nodiscard]] nex::analysis::TypeRef type_of(const flow::Item& item) const {
        const auto* local = std::get_if<flow::LocalId>(&item);
        return local != nullptr ? graph_.get().locals[local->index].type
                                : graph_.get().temps[std::get<flow::TempId>(item).index].type;
    }

    [[nodiscard]] static std::string named(const flow::Item& item) {
        const auto* local = std::get_if<flow::LocalId>(&item);
        return local != nullptr ? std::format("local {}", local->index)
                                : std::format("%{}", std::get<flow::TempId>(item).index + 1);
    }

    void hold(const flow::Item& item, std::string label) {
        if (types_.get().needs(type_of(item))) {
            release_emptied(item);
            EXPECT_TRUE(held_.emplace(item, std::move(label)).second)
                << named(item) << " is overwritten";
            if (const auto* local = std::get_if<flow::LocalId>(&item)) {
                moved_.erase(*local);
            }
            // A var that is given a new value keeps its place.
            if (ends_with_statement(item)) {
                made_.insert_or_assign(item, ++clock_);
            } else {
                made_.try_emplace(item, ++clock_);
            }
        }
    }

    [[nodiscard]] bool ends_with_statement(const flow::Item& item) const {
        const auto* local = std::get_if<flow::LocalId>(&item);
        if (local == nullptr) {
            return true;
        }
        const flow::LocalKind kind = graph_.get().locals[local->index].kind;
        return kind == flow::LocalKind::join || kind == flow::LocalKind::scrutinee;
    }

    // The last made is dropped first: of all that is held where a statement is left early, and else
    // of the temporaries, and of the bindings and take parameters. The binding of an arm that ends
    // is dropped before the temporaries of the arm, which last as long as the statement.
    void expect_last_made(const flow::Item& item, bool leaves) {
        for (const auto& [other, label] : held_) {
            const auto* local = std::get_if<flow::LocalId>(&other);
            const bool stays = local != nullptr &&
                               (graph_.get().result == *local ||
                                graph_.get().locals[local->index].mode == nex::AccessMode::edit);
            if (!stays && held_.contains(item) &&
                (leaves || ends_with_statement(other) == ends_with_statement(item))) {
                EXPECT_LE(made_[other], made_[item])
                    << named(item) << " is dropped before " << label << ", which was made later";
            }
        }
    }

    // What the item held, which is empty now.
    std::optional<std::string> release(const flow::Item& item) {
        const auto found = held_.find(item);
        if (found == held_.end()) {
            return std::nullopt;
        }
        std::string label = std::move(found->second);
        held_.erase(found);
        return label;
    }

    void drop(const flow::Item& item, Held held) {
        const std::optional<std::string> label = release(item);
        if (held == Held::held) {
            EXPECT_TRUE(label) << named(item) << " is dropped and holds nothing";
        } else if (held == Held::maybe) {
            EXPECT_TRUE(
                std::ranges::contains(plan_.get().flagged(), ownership::Flagged{.item = item}))
                << named(item) << " has no flag";
        } else {
            EXPECT_FALSE(label) << named(item) << " is said to be empty and holds a value";
        }
        if (label) {
            events_.push_back(std::format("~{}", *label));
        }
    }

    [[nodiscard]] bool is_lent(const flow::Item& item) const {
        const auto* local = std::get_if<flow::LocalId>(&item);
        return local != nullptr && graph_.get().locals[local->index].kind == flow::LocalKind::lent;
    }

    void ended(const flow::Item& item) {
        if (is_lent(item)) {
            release(item);
        }
        release_emptied(item);
        EXPECT_FALSE(held_.contains(item)) << named(item) << " is lost";
    }

    // Whether the field was moved out of the local on this path.
    [[nodiscard]] bool moved(const flow::LocalId local, std::string_view field) const {
        const auto found = moved_.find(local);
        return found != moved_.end() && found->second.contains(field);
    }

    // A value with no field left that needs cleanup holds nothing.
    void release_emptied(const flow::Item& item) {
        const auto* local = std::get_if<flow::LocalId>(&item);
        if (local == nullptr || !moved_.contains(*local)) {
            return;
        }
        const auto fields = types_.get().fields_of(type_of(item));
        if (std::ranges::all_of(fields, [&](const ownership::CleanupField& field) {
                return moved(*local, field.name);
            })) {
            held_.erase(item);
        }
    }

    void drop_field(const flow::Item& item, flow::LocalId local, nex::names::SymbolId field) {
        const auto found = held_.find(item);
        const std::string_view name = nex::names::symbol(resolution_.get(), field).name;
        if (found != held_.end() && !moved(local, name)) {
            events_.push_back(std::format("~{}.{}", found->second, name));
        }
        moved_[local].insert(name);
    }

    // The drops of one value by its fields: all that it still holds, or with one_field the field
    // that a store replaces.
    void drop_fields(std::span<const ownership::PlannedDrop> drops, bool one_field) {
        const flow::Item item = drops.front().item;
        const flow::LocalId local = std::get<flow::LocalId>(item);
        const auto found = held_.find(item);
        for (const ownership::CleanupField& field : types_.get().fields_of(type_of(item))) {
            const auto planned = std::ranges::find_if(drops, [&](const auto& drop) {
                return drop.field && drop.field->symbol == field.symbol;
            });
            if (planned == drops.end()) {
                EXPECT_TRUE(one_field || found == held_.end() || moved(local, field.name))
                    << named(item) << "." << field.name << " is lost";
            } else if (planned->field && planned->field->held == Held::held &&
                       drops.front().held == Held::held) {
                EXPECT_FALSE(moved(local, field.name))
                    << named(item) << "." << field.name << " is dropped after its move";
            }
        }
        for (const ownership::PlannedDrop& drop : drops) {
            if (!drop.field) {
                ADD_FAILURE() << named(item) << " is dropped whole among its fields";
                continue;
            }
            drop_field(item, local, drop.field->symbol);
        }
    }

    // Takes the drops by fields of the first value off the list, and performs them.
    void drop_first(std::span<const ownership::PlannedDrop>& drops, bool one_field = false) {
        const flow::Item item = drops.front().item;
        std::size_t count = 1;
        while (count < drops.size() && drops[count].item == item) {
            ++count;
        }
        drop_fields(drops.first(count), one_field);
        drops = drops.subspan(count);
    }

    // Performs the drops before a scope end, which is in an exit chain or not.
    void drop_all(std::span<const ownership::PlannedDrop> drops, bool chain) {
        while (!drops.empty()) {
            const ownership::PlannedDrop& planned = drops.front();
            EXPECT_NE(planned.held, Held::empty);
            expect_last_made(planned.item, chain);
            if (planned.field) {
                const flow::Item item = planned.item;
                drop_first(drops);
                held_.erase(item);
            } else {
                drop(planned.item, planned.held);
                drops = drops.subspan(1);
            }
        }
    }

    void step(const flow::Instruction& instruction, Point point) {
        const std::span<const ownership::PlannedDrop> drops = plan_.get().before(point);
        if (const auto* end = std::get_if<flow::EndScope>(&instruction.data)) {
            drop_all(drops, graph_.get().blocks[point.block].chain);
            ended(end->item);
            return;
        }
        EXPECT_TRUE(drops.empty());
        if (const auto* begin = std::get_if<flow::Begin>(&instruction.data)) {
            ended(begin->item);
            made_.erase(begin->item);
            const auto* local = std::get_if<flow::LocalId>(&begin->item);
            if (local != nullptr && std::ranges::contains(graph_.get().parameters, *local)) {
                hold(*local, std::string{graph_.get().locals[local->index].name});
            }
            return;
        }
        std::optional<std::string> taken;  // what the instruction consumes, the last of it
        for (const flow::TempId temp : flow::consumed(instruction)) {
            if (std::optional<std::string> label = release(temp)) {
                taken = std::move(label);
            }
        }
        std::visit([&](const auto& data) { perform(data, taken, point); }, instruction.data);
    }

    void perform(const flow::Read& read, const std::optional<std::string>& taken, Point /*at*/) {
        const std::vector<flow::Projection>& way = read.place.projections;
        const bool moves = read.access == flow::Access::move &&
                           (way.empty() || way.back().kind == flow::ProjectionKind::payload);
        if (graph_.get().temps[read.result.index].owned && moves) {
            const std::optional<std::string> label = taken ? taken : release(read.place.root);
            hold(read.result, label.value_or("nothing"));
        }
        const auto* local = std::get_if<flow::LocalId>(&read.place.root);
        if (read.access == flow::Access::move && local != nullptr && way.size() == 1 &&
            way.front().kind != flow::ProjectionKind::payload) {
            EXPECT_TRUE(moved_[*local].insert(way.front().name).second) << "moved twice";
            const auto found = held_.find(flow::Item{*local});
            hold(read.result, std::format("{}.{}", found == held_.end() ? "nothing" : found->second,
                                          way.front().name));
        }
    }

    void perform(const flow::CallInstr& call, const std::optional<std::string>& /*taken*/,
                 Point /*at*/) {
        const flow::Callee& callee = graph_.get().callees[call.callee.index];
        events_.push_back(callee.symbol ? nex::names::symbol(resolution_.get(), *callee.symbol).name
                                        : std::string{callee.name});
        if (call.result) {
            hold(*call.result, events_.back());
        }
    }

    // A binding of the whole value holds what the source did, and one of a payload what its name
    // says. Each part that no binding takes is cleaned here, by no drop of the plan, and is written
    // as what the source held.
    void perform(const flow::Unpack& unpack, const std::optional<std::string>& /*taken*/,
                 Point /*at*/) {
        const std::optional<std::string> source = release(unpack.source);
        EXPECT_TRUE(source) << "an unpack of nothing";
        for (const flow::Unpacked& part : unpack.parts) {
            if (!part.binding) {
                events_.push_back("~" + source.value_or("nothing"));
            }
            if (part.binding) {
                hold(*part.binding,
                     part.path.empty() && source
                         ? *source
                         : std::string{graph_.get().locals[part.binding->index].name});
            }
        }
    }

    void perform(const flow::Init& init, const std::optional<std::string>& taken, Point /*at*/) {
        const flow::Local& local = graph_.get().locals[init.local.index];
        // What it is lent to edit is there all the time, and is cleaned by who lends it.
        if (is_lent(init.local) && local.mode == nex::AccessMode::edit) {
            hold(init.local, std::string{local.name});
        }
        if (taken) {
            hold(init.local, *taken);
        }
    }

    void perform(const flow::Store& store, const std::optional<std::string>& taken, Point at) {
        const auto* local = std::get_if<flow::LocalId>(&store.place.root);
        if (local == nullptr || store.place.projections.size() > 1) {
            return;
        }
        std::span<const ownership::PlannedDrop> fields =
            plan_.get().replaced_fields(at).value_or(std::span<const ownership::PlannedDrop>{});
        const bool by_fields = plan_.get().replaced_fields(at).has_value();
        while (!fields.empty()) {
            drop_first(fields, !store.place.projections.empty());
        }
        if (!store.place.projections.empty()) {
            const flow::Projection& step = store.place.projections.front();
            if (step.kind != flow::ProjectionKind::element) {
                moved_[*local].erase(step.name);
            }
            return;
        }
        if (by_fields) {
            held_.erase(flow::Item{*local});
        } else {
            drop(*local, plan_.get().old_value(at));
        }
        moved_.erase(*local);
        if (taken) {
            hold(*local, *taken);
        }
    }

    // Aggregates and defaults make a value. No other instruction makes one with cleanup.
    void perform(const auto& data, const std::optional<std::string>& /*taken*/, Point /*at*/) {
        if constexpr (requires { flow::TempId{data.result}; }) {
            if (graph_.get().temps[data.result.index].owned) {
                hold(data.result, "new");
            }
        }
    }

    [[nodiscard]] std::uint32_t tested(const flow::CaseTest& test, bool matches) {
        const flow::CaseSubject& subject = graph_.get().case_subjects[test.subject];
        const auto found = held_.find(subject.place.root);
        if (!matches && subject.name == "ok" && subject.place.projections.empty() &&
            found != held_.end()) {
            found->second += ".err";
        }
        return matches ? test.on_match.index : test.on_other.index;
    }

    void finish() {
        for (const auto& entry : std::map{moved_}) {
            release_emptied(entry.first);
        }
        for (const auto& [item, label] : held_) {
            const auto* local = std::get_if<flow::LocalId>(&item);
            if (local != nullptr && graph_.get().result == *local) {
                events_.push_back(std::format("return {}", label));
                continue;
            }
            EXPECT_TRUE(local != nullptr &&
                        graph_.get().locals[local->index].mode == nex::AccessMode::edit)
                << named(item) << " still holds " << label << " at the return";
        }
    }

    [[nodiscard]] bool next(const std::vector<bool>& outcomes) {
        const std::size_t at = asked_++;
        return at < outcomes.size() && outcomes[at];
    }

    std::reference_wrapper<const flow::Graph> graph_;
    std::reference_wrapper<const nex::names::Resolution> resolution_;
    std::reference_wrapper<ownership::CleanupTypes> types_;
    std::reference_wrapper<const ownership::CleanupPlan> plan_;
    std::map<flow::Item, std::string> held_;
    // By local: the fields that are empty.
    std::map<flow::LocalId, std::set<std::string_view>> moved_;
    std::map<flow::Item, std::size_t> made_;  // when each was made, since its storage began
    std::size_t clock_{};
    Events events_;
    std::size_t asked_{};
};

[[nodiscard]] Lowered lowered(std::string_view program) {
    return flow_fixture::lowered(
        {{.path = "main", .text = std::format("{}{}", kHelpers, program)}});
}

// The graph of f, or of another name, and its plan.
class Planned {
public:
    explicit Planned(std::string_view program, std::string_view name = "f")
        : from_{lowered(program)}, graph_{flow_fixture::graph_of(from_, name)},
          types_{from_.typed.checked.resolution, from_.typed.analysis} {
        if (graph_ != nullptr) {
            plan_ = ownership::plan_cleanup(*graph_, types_, {.with_drop_block = {}});
        }
    }

    // Each branch and case test of the path must have an outcome.
    [[nodiscard]] Events events(const std::vector<bool>& outcomes) {
        if (graph_ == nullptr) {
            return {};
        }
        Walk walk{*graph_, from_.typed.checked.resolution, types_, plan_};
        Events found = walk.run(outcomes);
        EXPECT_EQ(walk.asked(), outcomes.size());
        return found;
    }

    [[nodiscard]] Events flagged() const {
        return plan_.flagged() | std::views::transform([this](const ownership::Flagged& of) {
                   return of.field ? std::format("{}.{}", name_of(of.item), field_name(*of.field))
                                   : name_of(of.item);
               }) |
               std::ranges::to<Events>();
    }

    // Each scope end that drops, as "end: ...", and each store that does, as "store: ...", in
    // block order. A ? marks what a flag is tested for: after the value, that of the whole.
    [[nodiscard]] Events drops() const {
        Events found;
        for (std::uint32_t block = 0; block < graph_->blocks.size(); ++block) {
            const std::vector<flow::Instruction>& all = graph_->blocks[block].instructions;
            for (std::uint32_t at = 0; at < all.size(); ++at) {
                const Point point{.block = block, .at = at};
                const auto* store = std::get_if<flow::Store>(&all[at].data);
                if (const auto ended = plan_.before(point); !ended.empty()) {
                    found.push_back(std::format("end:{}", listed(ended)));
                }
                if (store == nullptr) {
                    continue;
                }
                if (const auto fields = plan_.replaced_fields(point)) {
                    found.push_back(std::format("store:{}", listed(*fields)));
                } else if (const Held held = plan_.old_value(point); held != Held::empty) {
                    const auto local = std::get<flow::LocalId>(store->place.root);
                    found.push_back(std::format("store: {}{}", graph_->locals[local.index].name,
                                                held == Held::maybe ? "?" : ""));
                }
            }
        }
        return found;
    }

    [[nodiscard]] const flow::Graph* graph() const noexcept { return graph_; }

    [[nodiscard]] const ownership::CleanupPlan& plan() const noexcept { return plan_; }

private:
    [[nodiscard]] std::string field_name(nex::names::SymbolId field) const {
        return std::string{nex::names::symbol(from_.typed.checked.resolution, field).name};
    }

    [[nodiscard]] std::string listed(std::span<const ownership::PlannedDrop> drops) const {
        std::string text;
        for (const ownership::PlannedDrop& planned : drops) {
            text +=
                std::format(" {}{}", name_of(planned.item), planned.held == Held::maybe ? "?" : "");
            if (planned.field) {
                text += std::format(".{}{}", field_name(planned.field->symbol),
                                    planned.field->held == Held::maybe ? "?" : "");
            }
        }
        return text;
    }

    [[nodiscard]] std::string name_of(const flow::Item& item) const {
        const auto* local = std::get_if<flow::LocalId>(&item);
        return local != nullptr ? std::string{graph_->locals[local->index].name}
                                : std::format("%{}", std::get<flow::TempId>(item).index + 1);
    }

    Lowered from_;
    const flow::Graph* graph_;
    ownership::CleanupTypes types_;
    ownership::CleanupPlan plan_;
};

// The events of f on one path.
[[nodiscard]] Events events(std::string_view program, const std::vector<bool>& outcomes = {},
                            std::string_view name = "f") {
    return Planned{program, name}.events(outcomes);
}

// ----- Types -----

TEST(OwnershipCleanup, ATypeHasCleanupWhereItHoldsAnOwnerByValue) {
    const Lowered made =
        lowered("struct Node { children: Vec<Node> }\n"
                "struct Plain { x: u8, side: Side }\n"
                "struct Deep { x: u8, at: Option<Two> }\n"
                "struct Box<T> { item: T }\n"
                "struct Pair<T, S> { item: Box<S>, count: usize, other: Option<T> }\n"
                "struct Stack<T> { items: Vec<T> }\n"
                "enum Tree { leaf, node(u8, Deep) }\n"
                "enum Flat { leaf, node(u8, Plain) }\n"
                "fn f(yes0: File, yes1: Vec<u8>, yes2: String, yes3: [File; 2],"
                " yes4: Option<File>, yes5: Result<File, IoError>, yes6: Result<u8, Fault>,"
                " yes7: Two, yes8: Node, yes9: Deep, yes10: Tree, yes11: Fault, yes12: Box<File>,"
                " yes13: Pair<u8, File>, yes14: Pair<File, u8>, yes15: Stack<u8>,"
                " yes16: Option<[Two; 1]>,"
                " no0: u8, no1: str, no2: View<File>, no3: [u8; 2], no4: Option<u8>,"
                " no5: Result<u8, IoError>, no6: Side, no7: Plain, no8: Flat, no9: Box<u8>,"
                " no10: Pair<u8, u8>, no11: IoError, no12: Option<View<Two>>) { }\n");
    const flow::Graph* graph = flow_fixture::graph_of(made, "f");
    ASSERT_NE(graph, nullptr);
    ownership::CleanupTypes types{made.typed.checked.resolution, made.typed.analysis};
    std::size_t asked = 0;
    for (const flow::LocalId id : graph->parameters) {
        const flow::Local& local = graph->locals[id.index];
        EXPECT_EQ(types.needs(local.type), local.name.starts_with("yes")) << local.name;
        ++asked;
    }
    EXPECT_EQ(asked, 30);
}

// ----- Bindings and parameters (IR-ORDER) -----

TEST(OwnershipCleanup, BindingsThenParametersAreDroppedInReverse) {
    constexpr std::string_view kText{"fn f(take p: File, other: File, take q: File) {\n"
                                     "    let x = one()\n    let y = two()\n}\n"};
    Planned planned{kText};
    EXPECT_EQ(planned.events({}), (Events{"one", "two", "~two", "~one", "~q", "~p"}));
    EXPECT_EQ(planned.flagged(), Events{});
}

TEST(OwnershipCleanup, AnExitDropsWhatIsInitializedInnermostFirst) {
    constexpr std::string_view kReturn{
        "fn f(flag: bool, take p: File) {\n    let x = one()\n"
        "    if flag {\n        let y = two()\n        return\n    }\n"
        "    let z = three()\n}\n"};
    EXPECT_EQ(events(kReturn, {true}), (Events{"one", "two", "~two", "~one", "~p"}));
    EXPECT_EQ(events(kReturn, {false}), (Events{"one", "three", "~three", "~one", "~p"}));

    constexpr std::string_view kQuestion{
        "fn f(take p: File) throws(IoError) {\n"
        "    let x = one()\n    let y = open()?\n    touch(y)\n}\n"};
    EXPECT_EQ(events(kQuestion, {true}), (Events{"one", "open", "touch", "~open", "~one", "~p"}));
    EXPECT_EQ(events(kQuestion, {false}), (Events{"one", "open", "~open.err", "~one", "~p"}));

    EXPECT_EQ(events("fn f(take p: File, e: IoError) throws(IoError) {\n    let x = one()\n"
                     "    throw e\n}\n"),
              (Events{"one", "~one", "~p"}));
}

TEST(OwnershipCleanup, TheReceiverFollowsItsMode) {
    constexpr std::string_view kText{"struct S {\n    file: File,\n    fn peek() { }\n"
                                     "    edit fn reset(take next: File) { file = next }\n"
                                     "    edit fn change() { }\n"
                                     "    take fn end(take other: S) { }\n}\n"};
    EXPECT_EQ(events(kText, {}, "S.peek"), Events{});
    // A store to a part takes the value, and what it replaces is not in the plan.
    EXPECT_EQ(events(kText, {}, "S.reset"), Events{});
    EXPECT_EQ(events(kText, {}, "S.change"), Events{});
    EXPECT_EQ(events(kText, {}, "S.end"), (Events{"~other", "~self"}));
}

TEST(OwnershipCleanup, WhatIsReturnedIsNotDropped) {
    EXPECT_EQ(events("fn f(take p: File) -> File {\n    let x = one()\n    let y = two()\n"
                     "    return x\n}\n"),
              (Events{"one", "two", "~two", "~p", "return one"}));
    EXPECT_EQ(
        events("fn f(take p: File) -> File throws(IoError) {\n    return pick(one(), take p)\n}\n"),
        (Events{"one", "pick", "~one", "return pick"}));
    EXPECT_EQ(events("fn f(take p: File) -> File => pick(one(), take p)\n"),
              (Events{"one", "pick", "~one", "return pick"}));
}

// ----- Moves (IR-MOVED) -----

TEST(OwnershipCleanup, AValueMovedOnOneBranchNeedsAFlag) {
    Planned planned{"fn f(flag: bool, take p: File, take q: File) {\n"
                    "    if flag {\n        keep(take p)\n    }\n    touch(q)\n}\n"};
    EXPECT_EQ(planned.events({true}), (Events{"keep", "touch", "~q"}));
    EXPECT_EQ(planned.events({false}), (Events{"touch", "~q", "~p"}));
    EXPECT_EQ(planned.flagged(), Events{"p"});
}

TEST(OwnershipCleanup, AValueMovedOnEveryBranchIsNotPlanned) {
    Planned planned{
        "fn f(flag: bool, take p: File) {\n"
        "    if flag {\n        keep(take p)\n    } else {\n        keep(take p)\n    }\n}\n"};
    EXPECT_EQ(planned.events({true}), Events{"keep"});
    EXPECT_EQ(planned.events({false}), Events{"keep"});
    EXPECT_EQ(planned.flagged(), Events{});
}

TEST(OwnershipCleanup, EachPassOfALoopStartsAnew) {
    Planned planned{"fn f(n: usize, flag: bool) {\n    for _ in 0..n {\n        let x = one()\n"
                    "        if flag {\n            keep(take x)\n        }\n    }\n}\n"};
    EXPECT_EQ(planned.events({true, true, true, false, true, true, false}),
              (Events{"one", "keep", "one", "~one", "one", "keep"}));
    EXPECT_EQ(planned.flagged(), Events{"x"});
}

TEST(OwnershipCleanup, AVarMovedAndGivenBackInALoopIsHeld) {
    Planned planned{
        "fn f(n: usize, flag: bool) {\n    var x = one()\n    for _ in 0..n {\n"
        "        if flag {\n            keep(take x)\n            x = two()\n        }\n"
        "    }\n}\n"};
    EXPECT_EQ(planned.events({true, true, true, true, true, false, false}),
              (Events{"one", "keep", "two", "keep", "two", "~two"}));
    EXPECT_EQ(planned.flagged(), Events{});
}

// The move in one pass is seen where the next one leaves.
TEST(OwnershipCleanup, AMoveInALoopReachesTheExitOfALaterPass) {
    Planned planned{"fn f(n: usize, a: bool, b: bool) {\n    var x = one()\n    for _ in 0..n {\n"
                    "        if b {\n            return\n        }\n"
                    "        x = two()\n        if a {\n            keep(take x)\n        }\n"
                    "    }\n}\n"};
    EXPECT_EQ(planned.events({true, true}), (Events{"one", "~one"}));
    EXPECT_EQ(planned.events({true, false, true, true, true}),
              (Events{"one", "two", "~one", "keep"}));
    EXPECT_EQ(planned.events({true, false, false, true, false, true, false}),
              (Events{"one", "two", "~one", "two", "~two", "keep"}));
    EXPECT_EQ(planned.flagged(), Events{"x"});
}

TEST(OwnershipCleanup, QuestionCatchAndDiscardMoveTheirOperand) {
    constexpr std::string_view kQuestion{"fn f(take r: Result<File, IoError>) throws(IoError) {\n"
                                         "    let x = r?\n    touch(x)\n}\n"};
    EXPECT_EQ(events(kQuestion, {true}), (Events{"touch", "~r"}));
    EXPECT_EQ(events(kQuestion, {false}), Events{"~r.err"});
    constexpr std::string_view kCatch{"fn f(take r: Result<File, IoError>) {\n"
                                      "    let x = r catch one()\n    touch(x)\n}\n"};
    EXPECT_EQ(events(kCatch, {true}), (Events{"touch", "~r"}));
    EXPECT_EQ(events(kCatch, {false}), (Events{"one", "~r.err", "touch", "~one"}));
    // Dropped where the statement ends, and not again with the parameters.
    EXPECT_EQ(events("fn f(take r: Result<File, IoError>, take p: File) {\n    _ = r\n"
                     "    touch(p)\n}\n"),
              (Events{"~r", "touch", "~p"}));
    EXPECT_EQ(events("fn f() {\n    _ = open()\n    touch(one())\n}\n"),
              (Events{"open", "~open", "one", "touch", "~one"}));
}

TEST(OwnershipCleanup, AFailingCloseConsumes) {
    constexpr std::string_view kText{"fn f(take p: File, take q: File) throws(IoError) {\n"
                                     "    p.close()?\n    touch(q)\n}\n"};
    EXPECT_EQ(events(kText, {true}), (Events{"close", "touch", "~q"}));
    EXPECT_EQ(events(kText, {false}), (Events{"close", "~q"}));
}

// The error owns a file, so it is dropped or passed on as a success is.
TEST(OwnershipCleanup, AnErrorWithCleanupIsAValueToo) {
    constexpr std::string_view kQuestion{"fn f() throws(Fault) {\n    let x = risky()?\n}\n"};
    EXPECT_EQ(events(kQuestion, {true}), (Events{"risky", "~risky"}));
    EXPECT_EQ(events(kQuestion, {false}), (Events{"risky", "return risky.err"}));
    constexpr std::string_view kCatch{"fn f(take p: File) {\n"
                                      "    let x = risky() catch |e| {\n        touch(p)\n"
                                      "        return\n    }\n}\n"};
    EXPECT_EQ(events(kCatch, {true}), (Events{"risky", "~risky", "~p"}));
    EXPECT_EQ(events(kCatch, {false}), (Events{"risky", "touch", "~risky.err", "~p"}));
    constexpr std::string_view kThrow{"fn f() -> File throws(Fault) {\n"
                                      "    return open() catch {\n"
                                      "        throw .lost(one())\n    }\n}\n"};
    EXPECT_EQ(events(kThrow, {true}), (Events{"open", "return open"}));
    EXPECT_EQ(events(kThrow, {false}), (Events{"open", "one", "~open.err", "return new"}));
}

// ----- Temporaries (IR-TEMP) -----

TEST(OwnershipCleanup, TemporariesAreDroppedInReverseAtTheEndOfTheirStatement) {
    EXPECT_EQ(events("fn f(take p: File) {\n    look(one(), two())\n    touch(p)\n}\n"),
              (Events{"one", "two", "look", "~two", "~one", "touch", "~p"}));
    EXPECT_EQ(events("fn f(take p: File) {\n    let x = pick(one(), two())\n    touch(p)\n}\n"),
              (Events{"one", "two", "pick", "~one", "touch", "~pick", "~p"}));
}

// The events of f, which holds what three made around a statement that needs an open to succeed.
[[nodiscard]] Events around(std::string_view statement, bool opened) {
    return events(
        std::format("fn f() throws(IoError) {{\n    let x = three()\n    {}\n}}\n", statement),
        {opened});
}

TEST(OwnershipCleanup, TheArgumentsBeforeAFailureAreDropped) {
    const Events failed{"three", "one", "open", "~open.err", "~one", "~three"};
    EXPECT_EQ(around("look(one(), open()?)", false), failed);
    EXPECT_EQ(around("look(one(), open()?)", true),
              (Events{"three", "one", "open", "look", "~open", "~one", "~three"}));
    EXPECT_EQ(around("own(one(), open()?)", false), failed);
    EXPECT_EQ(around("own(one(), open()?)", true),
              (Events{"three", "one", "open", "own", "~three"}));
}

TEST(OwnershipCleanup, ThePartsBeforeAFailureAreDropped) {
    const Events failed{"three", "one", "open", "~open.err", "~one", "~three"};
    const Events built{"three", "one", "open", "~new", "~three"};
    EXPECT_EQ(around("let t = Two { x: one(), y: open()? }", false), failed);
    EXPECT_EQ(around("let t = Two { x: one(), y: open()? }", true), built);
    EXPECT_EQ(around("let t = [one(), open()?]", false), failed);
    EXPECT_EQ(around("let t = [one(), open()?]", true), built);
}

// The example of the spec: the joined value is made after the temporary of pass(a), so it is
// dropped before it, though its storage begins first.
TEST(OwnershipCleanup, AJoinedValueIsDroppedByWhenItIsMade) {
    constexpr std::string_view kText{
        "fn f(take r: Result<File, IoError>, take a: File, take b: File) {\n"
        "    touch(r catch pick(pass(take a), take b))\n}\n"};
    EXPECT_EQ(events(kText, {false}),
              (Events{"pass", "pick", "touch", "~pick", "~pass", "~r.err"}));
    EXPECT_EQ(events(kText, {true}), (Events{"touch", "~r", "~b", "~a"}));
}

TEST(OwnershipCleanup, NestedJoinsAreDroppedByWhenTheyAreMade) {
    constexpr std::string_view kCatch{
        "fn f(take r: Result<File, IoError>) {\n"
        "    look(one(), r catch pick(two(), open() catch pick(three(), one())))\n}\n"};
    EXPECT_EQ(events(kCatch, {true}), (Events{"one", "look", "~r", "~one"}));
    // The file of open moves into pick, and what pick gives is the joined value.
    EXPECT_EQ(events(kCatch, {false, true}),
              (Events{"one", "two", "open", "pick", "look", "~pick", "~two", "~r.err", "~one"}));
    EXPECT_EQ(events(kCatch, {false, false}),
              (Events{"one", "two", "open", "three", "one", "pick", "pick", "look", "~pick",
                      "~three", "~open.err", "~two", "~r.err", "~one"}));

    // Lent on, so both joined values are held at the end.
    constexpr std::string_view kMatch{
        "fn same(x: File) -> File => one()\n"
        "fn f(a: Side, b: Side) {\n    touch(match a {\n"
        "        .left => same(match b { .left => pick(one(), two()), .right => three() }),\n"
        "        .right => pick(two(), three()),\n    })\n}\n"};
    EXPECT_EQ(events(kMatch, {true, true}),
              (Events{"one", "two", "pick", "same", "touch", "~same", "~pick", "~one"}));
    EXPECT_EQ(events(kMatch, {true, false, true}),
              (Events{"three", "same", "touch", "~same", "~three"}));
    EXPECT_EQ(events(kMatch, {false, true}),
              (Events{"two", "three", "pick", "touch", "~pick", "~two"}));
}

TEST(OwnershipCleanup, AScrutineeIsDroppedAfterWhatItsArmsMake) {
    constexpr std::string_view kText{"fn f() {\n    match open() {\n"
                                     "        .ok(_) => look(one(), two()),\n"
                                     "        .err(_) => { let x = three() },\n    }\n}\n"};
    // What no binding takes of it is cleaned on entry to the arm (ADR 0056).
    EXPECT_EQ(events(kText, {true}),
              (Events{"open", "~open", "one", "two", "look", "~two", "~one"}));
    EXPECT_EQ(events(kText, {false, true}), (Events{"open", "~open.err", "three", "~three"}));
    // The value joined around the match is made after the scrutinee, and its storage begins before.
    constexpr std::string_view kInside{
        "fn f(take r: Result<File, IoError>) {\n    touch(r catch match open() {\n"
        "        .ok(_) => one(),\n        .err(_) => two(),\n    })\n}\n"};
    EXPECT_EQ(events(kInside, {false, true}),
              (Events{"open", "~open", "one", "touch", "~one", "~r.err"}));
    EXPECT_EQ(events(kInside, {false, false, true}),
              (Events{"open", "~open.err", "two", "touch", "~two", "~r.err"}));
    // An arm that binds the whole value takes it.
    EXPECT_EQ(events("fn f(take p: File) {\n    match open() {\n        whole => {\n"
                     "            touch(p)\n            _ = whole\n        }\n    }\n"
                     "    touch(p)\n}\n"),
              (Events{"open", "touch", "~open", "touch", "~p"}));
}

TEST(OwnershipCleanup, AnExitFromInsideAStatementDropsTheInnerScopesFirst) {
    constexpr std::string_view kHandler{"fn f(take p: File) {\n    look(one(), open() catch |e| {\n"
                                        "        let x = two()\n        touch(three())\n"
                                        "        return\n    })\n}\n"};
    EXPECT_EQ(events(kHandler, {false}), (Events{"one", "open", "two", "three", "touch", "~three",
                                                 "~two", "~open.err", "~one", "~p"}));
    EXPECT_EQ(events(kHandler, {true}), (Events{"one", "open", "look", "~open", "~one", "~p"}));

    // The return is itself a statement with a temporary, on top of those of the statement around
    // it, and the arm after it makes more of them.
    constexpr std::string_view kArm{
        "fn f(s: Side) -> File {\n    let x = pick(one(), match s {\n"
        "        .left => open() catch |e| { return pick(two(), three()) },\n"
        "        .right => pick(two(), pass(three())),\n    })\n    return x\n}\n"};
    EXPECT_EQ(events(kArm, {true, false}), (Events{"one", "open", "two", "three", "pick", "~two",
                                                   "~open.err", "~one", "return pick"}));
    EXPECT_EQ(events(kArm, {true, true}), (Events{"one", "open", "pick", "~one", "return pick"}));
    EXPECT_EQ(events(kArm, {false, true}), (Events{"one", "two", "three", "pass", "pick", "pick",
                                                   "~two", "~one", "return pick"}));
}

// The binding of an arm or a handler begins inside the statement, and what the statement makes
// after it is dropped before it where the statement is left early. Where the arm ends, the binding
// ends with it, and the temporaries last on.
TEST(OwnershipCleanup, AnExitDropsTemporariesBeforeTheBindingTheyWereMadeAfter) {
    constexpr std::string_view kMatch{"fn f() throws(IoError) {\n"
                                      "    touch(match held() { s => pick(two(), open()?) })\n}\n"};
    EXPECT_EQ(events(kMatch, {false}),
              (Events{"held", "two", "open", "~open.err", "~two", "~held"}));
    EXPECT_EQ(events(kMatch, {true}),
              (Events{"held", "two", "open", "pick", "~held", "touch", "~pick", "~two"}));
    constexpr std::string_view kCatch{"fn f() throws(IoError) {\n"
                                      "    touch(risky() catch |e| pick(two(), open()?))\n}\n"};
    EXPECT_EQ(events(kCatch, {true}), (Events{"risky", "touch", "~risky"}));
    EXPECT_EQ(events(kCatch, {false, false}),
              (Events{"risky", "two", "open", "~open.err", "~two", "~risky.err"}));
    EXPECT_EQ(events(kCatch, {false, true}),
              (Events{"risky", "two", "open", "pick", "~risky.err", "touch", "~pick", "~two"}));
}

TEST(OwnershipCleanup, AnExitFromNestedArmsDropsEachBindingInItsPlace) {
    EXPECT_EQ(events("fn f() throws(IoError) {\n    look(three(), match held() {\n"
                     "        s => pick(two(), match other() { t => pick(one(), open()?) })\n"
                     "    })\n}\n",
                     {false}),
              (Events{"three", "held", "two", "other", "one", "open", "~open.err", "~one", "~other",
                      "~two", "~held", "~three"}));
    // The inner arm has ended, and its binding with it.
    EXPECT_EQ(events("fn f() throws(IoError) {\n    touch(match held() {\n"
                     "        s => pick(match other() { t => pick(two(), one()) }, open()?)\n"
                     "    })\n}\n",
                     {false}),
              (Events{"held", "other", "two", "one", "pick", "~other", "open", "~open.err", "~pick",
                      "~two", "~held"}));
    // Nothing of the statement is made after x.
    EXPECT_EQ(events("fn f() {\n    touch(match held() {\n        s => pick(two(), open() catch {\n"
                     "            let x = three()\n            return\n        })\n    })\n}\n",
                     {false}),
              (Events{"held", "two", "open", "three", "~three", "~open.err", "~two", "~held"}));
}

// The right operand runs on some paths only. What the condition made ends after the whole if.
TEST(OwnershipCleanup, AnOperandThatDidNotRunMakesNothing) {
    constexpr std::string_view kText{"fn f(n: usize, flag: bool, take p: File) {\n"
                                     "    for _ in 0..n {\n"
                                     "        if flag && ready(one()) {\n            touch(p)\n"
                                     "        }\n    }\n}\n"};
    EXPECT_EQ(events(kText, {true, true, true, true, false, true, true, false, false}),
              (Events{"one", "ready", "touch", "~one", "one", "ready", "~one", "~p"}));
}

TEST(OwnershipCleanup, ATestBlockDropsWhatItMade) {
    constexpr std::string_view kText{
        "test \"t\" {\n    let x = one()\n    look(two(), open()?)\n}\n"};
    EXPECT_EQ(events(kText, {true}, "\"t\""),
              (Events{"one", "two", "open", "look", "~open", "~two", "~one"}));
    EXPECT_EQ(events(kText, {false}, "\"t\""),
              (Events{"one", "two", "open", "~open.err", "~two", "~one"}));
}

// ----- Stores (IR-STORE) -----

TEST(OwnershipCleanup, AStoreDropsWhatItReplaces) {
    // y begins after x is first initialized, so x keeps its place after it.
    EXPECT_EQ(events("fn f() {\n    var x = one()\n    let y = two()\n    x = three()\n}\n"),
              (Events{"one", "two", "three", "~one", "~two", "~three"}));
    EXPECT_EQ(events("fn f(edit p: File) {\n    p = one()\n    p = two()\n}\n"),
              (Events{"one", "~p", "two", "~one"}));
    EXPECT_EQ(events("fn f(take p: File) {\n    p = one()\n}\n"), (Events{"one", "~p", "~one"}));
}

TEST(OwnershipCleanup, AStoreToAMovedVarDropsNothing) {
    EXPECT_EQ(events("fn f() {\n    var x = one()\n    x = pass(take x)\n}\n"),
              (Events{"one", "pass", "~pass"}));
    Planned planned{
        "fn f(flag: bool) {\n    var x = one()\n    if flag {\n        keep(take x)\n    }\n"
        "    x = two()\n}\n"};
    EXPECT_EQ(planned.events({true}), (Events{"one", "keep", "two", "~two"}));
    EXPECT_EQ(planned.events({false}), (Events{"one", "two", "~one", "~two"}));
    // For the store alone: at the end x is held on both ways.
    EXPECT_EQ(planned.flagged(), Events{"x"});
}

TEST(OwnershipCleanup, AStoreThatIsNotReachedKeepsTheOldValue) {
    constexpr std::string_view kText{"fn f() throws(IoError) {\n    var x = one()\n"
                                     "    x = open()?\n}\n"};
    EXPECT_EQ(events(kText, {false}), (Events{"one", "open", "~open.err", "~one"}));
    EXPECT_EQ(events(kText, {true}), (Events{"one", "open", "~one", "~open"}));
}

TEST(OwnershipCleanup, AStoreOfNoCleanupReplacesNothing) {
    const Planned planned{"fn f() {\n    var n: u8 = 1\n    n = 2\n}\n"};
    ASSERT_NE(planned.graph(), nullptr);
    for (std::uint32_t at = 0; at < planned.graph()->blocks.front().instructions.size(); ++at) {
        EXPECT_EQ(planned.plan().old_value({.block = 0, .at = at}), Held::empty);
    }
}

// ----- More values than one batch of the plan takes -----

// The names of the locals dropped, along the way that takes no branch, which passes every scope end
// in the order they run.
[[nodiscard]] std::vector<std::pair<std::string, Held>>
drops_without_branches(const Planned& planned) {
    const flow::Graph& graph = *planned.graph();
    std::vector<std::pair<std::string, Held>> found;
    for (std::uint32_t block = 0;;) {
        const flow::Block& passed = graph.blocks[block];
        for (std::uint32_t at = 0; at < passed.instructions.size(); ++at) {
            for (const ownership::PlannedDrop& drop :
                 planned.plan().before({.block = block, .at = at})) {
                const auto* local = std::get_if<flow::LocalId>(&drop.item);
                if (local == nullptr) {
                    ADD_FAILURE() << "a drop of what is no local, in block " << block;
                    return found;
                }
                found.emplace_back(graph.locals[local->index].name, drop.held);
            }
        }
        if (const auto* jump = std::get_if<flow::Jump>(&passed.terminator)) {
            block = jump->target.index;
        } else if (const auto* branch = std::get_if<flow::Branch>(&passed.terminator)) {
            block = branch->on_false.index;
        } else {
            return found;
        }
    }
}

// How many drops all blocks plan.
[[nodiscard]] std::size_t planned_drops(const Planned& planned) {
    const flow::Graph& graph = *planned.graph();
    std::size_t count = 0;
    for (std::uint32_t block = 0; block < graph.blocks.size(); ++block) {
        for (std::uint32_t at = 0; at < graph.blocks[block].instructions.size(); ++at) {
            count += planned.plan().before({.block = block, .at = at}).size();
        }
    }
    return count;
}

// A function of that many parameters: every third is held at the end, moved on one way, or moved on
// every way.
[[nodiscard]] std::string every_third(std::size_t values) {
    std::string parameters = "flag: bool";
    std::string body;
    for (std::size_t at = 0; at < values; ++at) {
        parameters += std::format(", take p{}: File", at);
        if (at % 3 == 1) {
            body += std::format("    if flag {{\n        keep(take p{})\n    }}\n", at);
        } else if (at % 3 == 2) {
            body += std::format("    keep(take p{})\n", at);
        }
    }
    return std::format("fn f({}) {{\n{}}}\n", parameters, body);
}

// Every third parameter is held at the end, moved on one way, or moved on every way, so each kind
// stands on both sides of the 64th and of the 128th value.
TEST(OwnershipCleanup, ThePlanOfManyValuesTellsEachFromTheOthers) {
    constexpr std::size_t kValues = 130;
    // The last made is dropped first, and what is empty on every way is not dropped.
    std::vector<std::pair<std::string, Held>> drops;
    Events flagged;
    for (std::size_t at = kValues; at-- > 0;) {
        if (at % 3 != 2) {
            drops.emplace_back(std::format("p{}", at), at % 3 == 0 ? Held::held : Held::maybe);
        }
    }
    for (std::size_t at = 1; at < kValues; at += 3) {
        flagged.push_back(std::format("p{}", at));
    }

    const std::string program = every_third(kValues);
    const Planned planned{program};
    ASSERT_NE(planned.graph(), nullptr);
    EXPECT_EQ(drops_without_branches(planned), drops);
    // The blocks off that way plan none.
    EXPECT_EQ(planned_drops(planned), drops.size());
    EXPECT_EQ(planned.flagged(), flagged);
}

// ----- Graphs that no source text lowers to -----

// Two ways into one run of scope ends, one of them past its first. The joined value j is made
// last and begins first, and each way drops it before the temporaries.
TEST(OwnershipCleanup, ARunThatIsEnteredHalfwayIsDroppedInOrderOnBothWays) {
    const Lowered types_of = lowered("fn f(take p: File) { }\n");
    const flow::Graph* source = flow_fixture::graph_of(types_of, "f");
    ASSERT_NE(source, nullptr);
    const nex::analysis::TypeRef file = source->locals.front().type;

    Draft draft;
    const flow::LocalId j = draft.add_local(flow::LocalKind::join, "", file);
    const flow::TempId flag = draft.add_temp({}, false);
    const flow::TempId first = draft.add_temp(file, true);
    const flow::TempId second = draft.add_temp(file, true);
    const flow::TempId last = draft.add_temp(file, true);
    const flow::BlockId entry = draft.add_block();
    const flow::BlockId long_way = draft.add_block();
    const flow::BlockId short_way = draft.add_block();
    const flow::BlockId end_second = draft.add_chain_block();
    const flow::BlockId end_first = draft.add_chain_block();
    const flow::BlockId end_join = draft.add_chain_block();
    const flow::BlockId done = draft.add_chain_block();
    const auto make = [&draft](flow::BlockId block, flow::TempId temp, std::string_view name) {
        const flow::CalleeId callee =
            draft.callee({.kind = flow::CalleeKind::builtin_function, .owner = {}, .name = name});
        draft.emit(block, flow::CallInstr{.result = temp, .callee = callee, .arguments = {}});
    };
    draft.graph().locals[j.index].marked = true;
    for (const flow::Item item : {flow::Item{j}, flow::Item{first}, flow::Item{second}}) {
        draft.emit(entry, flow::Begin{.item = item});
    }
    draft.emit(entry, flow::Const{.result = flag, .value = true});
    make(entry, first, "first");
    draft.end(entry, flow::Branch{.condition = flag, .on_true = long_way, .on_false = short_way});
    make(long_way, second, "second");
    make(long_way, last, "joined");
    draft.emit(long_way, flow::Init{.local = j, .value = last});
    draft.end(long_way, flow::Jump{.target = end_second});
    make(short_way, last, "joined");
    draft.emit(short_way, flow::Init{.local = j, .value = last});
    draft.end(short_way, flow::Jump{.target = end_first});
    draft.emit(end_second, flow::EndScope{.item = second});
    draft.end(end_second, flow::Jump{.target = end_first});
    draft.emit(end_first, flow::EndScope{.item = first});
    draft.end(end_first, flow::Jump{.target = end_join});
    draft.emit(end_join, flow::EndScope{.item = j});
    draft.end(end_join, flow::Jump{.target = done});
    draft.end(done, flow::ReturnTerminator{});

    ownership::CleanupTypes types{types_of.typed.checked.resolution, types_of.typed.analysis};
    const flow::Graph graph = draft.take();
    const ownership::CleanupPlan plan =
        ownership::plan_cleanup(graph, types, {.with_drop_block = {}});
    const auto events_on = [&](bool way) {
        return Walk{graph, types_of.typed.checked.resolution, types, plan}.run({way});
    };
    EXPECT_EQ(events_on(true),
              (Events{"first", "second", "joined", "~joined", "~second", "~first"}));
    EXPECT_EQ(events_on(false), (Events{"first", "joined", "~joined", "~first"}));
    // The long way has dropped j where the two meet.
    EXPECT_EQ(std::ranges::to<std::vector>(plan.before({.block = end_first.index, .at = 0})),
              (std::vector<ownership::PlannedDrop>{{.item = j, .held = Held::maybe},
                                                   {.item = first, .held = Held::held}}));
    EXPECT_EQ(std::ranges::to<std::vector>(plan.flagged()),
              (std::vector<ownership::Flagged>{{.item = j}}));
}

// ----- Unpack (ADR 0056), written into a lowered graph -----

// The events of f, whose arm takes its payload by an Unpack, on the path.
[[nodiscard]] Events unpacked_events(std::string_view program, const std::vector<bool>& outcomes) {
    Lowered made = lowered(program);
    const flow::Graph graph = flow_fixture::unpacked(made, "f", {"a"});
    ownership::CleanupTypes types{made.typed.checked.resolution, made.typed.analysis};
    const ownership::CleanupPlan plan =
        ownership::plan_cleanup(graph, types, {.with_drop_block = {}});
    return Walk{graph, made.typed.checked.resolution, types, plan}.run(outcomes);
}

// The binding is made where the Unpack is: after the temporaries of its statement that are made
// before the match, and before those of its arm.
TEST(OwnershipCleanup, AnUnpackedBindingIsDroppedInTheOrderOfItsMaking) {
    EXPECT_EQ(unpacked_events("fn f(c: bool) {\n"
                              "    match held() {\n"
                              "        .some(_) => {\n"
                              "            let a: File = one()\n"
                              "            look(two(), match other() {\n"
                              "                .some(_) => { return }\n"
                              "                .none => three()\n"
                              "            })\n"
                              "        }\n"
                              "        .none => {}\n"
                              "    }\n"
                              "}\n",
                              {true, true}),
              (Events{"held", "two", "other", "~other", "~two", "~a"}));
    EXPECT_EQ(unpacked_events("fn f(c: bool) {\n"
                              "    look(one(), match held() {\n"
                              "        .some(_) => {\n"
                              "            let a: File = two()\n"
                              "            return\n"
                              "        }\n"
                              "        .none => three()\n"
                              "    })\n"
                              "}\n",
                              {true}),
              (Events{"one", "held", "~a", "~one"}));
}

// ----- Lent bindings (ADR 0056), written into a lowered graph -----

// The events of f, whose pattern binding a is lent, on the path.
[[nodiscard]] Events lent_events(std::string_view program, nex::AccessMode mode,
                                 const std::vector<bool>& outcomes) {
    const Lowered made = lowered(program);
    const flow::Graph graph = flow_fixture::lent(made, "f", {"a"}, mode);
    ownership::CleanupTypes types{made.typed.checked.resolution, made.typed.analysis};
    const ownership::CleanupPlan plan =
        ownership::plan_cleanup(graph, types, {.with_drop_block = {}});
    EXPECT_TRUE(plan.flagged().empty());
    return Walk{graph, made.typed.checked.resolution, types, plan}.run(outcomes);
}

// It is never cleaned by the arm, however that is left, and a store to one that is lent to edit
// drops the old value (row 17).
TEST(OwnershipCleanup, ALentBindingIsCleanedOnlyWhereItIsStoredTo) {
    constexpr std::string_view kTouched{"fn f(take x: Option<File>, c: bool) {\n"
                                        "    match x {\n"
                                        "        .some(a) => {\n"
                                        "            touch(a)\n"
                                        "            if c { return }\n"
                                        "        }\n"
                                        "        .none => {}\n"
                                        "    }\n"
                                        "}\n"};
    for (const nex::AccessMode mode : {nex::AccessMode::read, nex::AccessMode::edit}) {
        for (const bool leaves : {false, true}) {
            EXPECT_EQ(lent_events(kTouched, mode, {true, leaves}), (Events{"touch", "~x"}));
        }
    }
    EXPECT_EQ(lent_events("fn f(take x: Option<File>) {\n"
                          "    match x {\n"
                          "        .some(a) => {\n"
                          "            a = one()\n"
                          "            a = two()\n"
                          "        }\n"
                          "        .none => {}\n"
                          "    }\n"
                          "}\n",
                          nex::AccessMode::edit, {true}),
              (Events{"one", "~a", "two", "~one", "~x"}));
}

// No program jumps back to the entry, but a graph that does still enters it with nothing held.
TEST(OwnershipCleanup, TheEntryOfALoopIsEnteredEmpty) {
    const Lowered types_of = lowered("fn f(take p: File) { }\n");
    const flow::Graph* source = flow_fixture::graph_of(types_of, "f");
    ASSERT_NE(source, nullptr);

    Draft draft;
    const flow::TempId flag = draft.add_temp({}, false);
    const flow::TempId made = draft.add_temp(source->locals.front().type, true);
    const flow::BlockId entry = draft.add_block();
    const flow::BlockId body = draft.add_block();
    const flow::BlockId done = draft.add_block();
    draft.emit(entry, flow::Const{.result = flag, .value = true});
    draft.end(entry, flow::Branch{.condition = flag, .on_true = body, .on_false = done});
    const flow::CalleeId callee =
        draft.callee({.kind = flow::CalleeKind::builtin_function, .owner = {}, .name = "made"});
    draft.emit(body, flow::CallInstr{.result = made, .callee = callee, .arguments = {}});
    draft.end(body, flow::Jump{.target = entry});
    draft.emit(done, flow::EndScope{.item = made});
    draft.end(done, flow::ReturnTerminator{});

    ownership::CleanupTypes types{types_of.typed.checked.resolution, types_of.typed.analysis};
    const ownership::CleanupPlan plan =
        ownership::plan_cleanup(draft.graph(), types, {.with_drop_block = {}});
    EXPECT_EQ(std::ranges::to<std::vector>(plan.before({.block = done.index, .at = 0})),
              (std::vector<ownership::PlannedDrop>{{.item = made, .held = Held::maybe}}));
}

// ----- Field moves (ADR 0055) -----

// f makes t of three files and then does the rest.
[[nodiscard]] Planned three(std::string_view rest) {
    return Planned{std::format("struct Three {{ a: File, b: File, c: File }}\n"
                               "fn eat(take t: Three) {{ }}\n"
                               "fn f(how: bool, take a: File, take b: File, take c: File) {{\n"
                               "    var t = Three {{ a: a, b: b, c: c }}\n{}}}\n",
                               rest),
                   "f"};
}

TEST(OwnershipCleanup, AValueWithAMovedFieldIsDroppedByItsFieldsInReverse) {
    const Planned moved = three("    keep(take t.b)\n");
    EXPECT_EQ(moved.drops(), Events{"end: t.c t.a"});
    EXPECT_EQ(moved.flagged(), Events{});
    const Planned on_one_way = three("    if how { keep(take t.b) }\n");
    EXPECT_EQ(on_one_way.drops(), Events{"end: t.c t.b? t.a"});
    EXPECT_EQ(on_one_way.flagged(), Events{"t.b"});
    const Planned all = three("    keep(take t.a)\n    keep(take t.b)\n    keep(take t.c)\n");
    EXPECT_EQ(all.drops(), Events{});
}

TEST(OwnershipCleanup, TheWholeHasAFlagBesideThoseOfItsFields) {
    const Planned planned = three("    if how { keep(take t.b) } else { eat(take t) }\n");
    EXPECT_EQ(planned.drops(), Events{"end: t?.c t?.b? t?.a"});
    EXPECT_EQ(planned.flagged(), (Events{"t", "t.b"}));
}

TEST(OwnershipCleanup, AStoreDropsOnlyWhatIsStillHeld) {
    // The field is empty, and after the store the value is one again.
    const Planned empty = three("    keep(take t.b)\n    t.b = one()\n");
    EXPECT_EQ(empty.drops(), (Events{"store:", "end: t"}));
    EXPECT_EQ(empty.flagged(), Events{});
    const Planned maybe = three("    if how { keep(take t.b) }\n    t.b = one()\n");
    EXPECT_EQ(maybe.drops(), (Events{"store: t.b?", "end: t"}));
    EXPECT_EQ(maybe.flagged(), Events{"t.b"});
    // A held field is a part like any other.
    const Planned held = three("    t.b = one()\n    keep(take t.b)\n");
    EXPECT_EQ(held.drops(), Events{"end: t.c t.a"});
    const Planned whole =
        three("    keep(take t.b)\n    t = Three { a: one(), b: two(), c: three() }\n");
    EXPECT_EQ(whole.drops(), (Events{"store: t.c t.a", "end: t"}));
}

// An instance of a generic struct has no IR, so each field that is left is listed.
TEST(OwnershipCleanup, AFieldOfAGenericStructIsSkippedWhereItIsMoved) {
    const Planned planned{"struct Shelf<T> { item: T, other: File }\n"
                          "fn f(take s: Shelf<File>) { keep(take s.other) }\n",
                          "f"};
    EXPECT_EQ(planned.drops(), Events{"end: s.item"});
}

// ----- Every accepted program -----

// Follows the paths of a graph, all choices of the first few branches. A walk fails the test where
// a value is dropped twice, lost or dropped out of order.
void walk_paths(const flow::Graph& graph, const Typed& typed) {
    constexpr std::size_t kChoices = 9;
    ownership::CleanupTypes types{typed.checked.resolution, typed.analysis};
    const ownership::CleanupPlan plan =
        ownership::plan_cleanup(graph, types, {.with_drop_block = {}});
    std::vector<bool> outcomes;
    for (;;) {
        Walk walk{graph, typed.checked.resolution, types, plan};
        static_cast<void>(walk.run(outcomes));
        // The next path: the last choice that was false becomes true.
        outcomes.resize(std::min(walk.asked(), kChoices));
        while (!outcomes.empty() && outcomes.back()) {
            outcomes.pop_back();
        }
        if (outcomes.empty()) {
            return;
        }
        outcomes.back() = true;
    }
}

TEST(OwnershipCleanup, EveryValueOfAnAcceptedProgramIsDroppedOnceAndInOrder) {
    std::size_t graphs = 0;
    const auto follow = [&graphs](const accepted_programs::Program& program) {
        const Typed& typed = program.typed;
        const auto found =
            ownership::check(typed.checked.map, typed.checked.package, typed.checked.resolution,
                             typed.analysis, nex::kDefaultMaxDiagnostics);
        ASSERT_TRUE(found) << program.name;
        if (!found->empty()) {
            return;  // a fail/ case of ownership
        }
        SCOPED_TRACE(program.name);
        flow::visit_graphs(typed.checked.map, typed.checked.package, typed.checked.resolution,
                           typed.analysis, [&](const flow::Graph& graph) {
                               walk_paths(graph, typed);
                               ++graphs;
                           });
    };
    std::ranges::for_each(accepted_programs::corpus(), follow);
    std::ranges::for_each(accepted_programs::checked_written(), follow);
    EXPECT_GT(graphs, 100);
}

}  // namespace

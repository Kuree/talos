//===- RandTrialSampler.h - Uniform sampling of a relation by trials ------===//
//
// A decision diagram counts the solutions of a relation, and a rank picks one.
// Some arithmetic relations, such as a bound on a product, have no diagram of
// a practical size, although many assignments satisfy them. A trial draws the
// inputs uniformly and keeps the assignment if it satisfies the relation, so
// every solution is equally likely (IEEE 1800-2023 18.5.9). Three rules make
// trials succeed more often and leave that distribution as it is:
//
//  - A conjunct x == g(other inputs), as for each bit of a sum with a known
//    value, defines x. Each assignment to the other inputs extends to one
//    assignment that satisfies the conjunct, so x needs no trial.
//  - Conjuncts without common inputs are tried apart. A uniform solution of
//    each is a uniform solution of all of them.
//  - Cheap and selective conjuncts are tried first, in groups without common
//    inputs. A conjunct that joins such groups is tried on their solutions.
//
// A known product defines its inputs only once it is known which of them are
// odd. SplitTrialSampler tries the two values of such a bit apart.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_RUNTIME_LIB_RANDTRIALSAMPLER_H
#define TALOS_RUNTIME_LIB_RANDTRIALSAMPLER_H

#include "talos/Runtime/RandModelCount.h"
#include "talos/Runtime/RandomSamplerPlan.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace talos::runtime {

class TrialSampler {
  using BooleanCircuit = random::BooleanCircuit;
  using PlanOpcode = random::PlanOpcode;

public:
  using ID = BooleanCircuit::ID;

  /// Prepare trials of `root` over all of `inputs`, whose variable indices
  /// are their positions. Adds gates to `circuit`, which must outlive this.
  TrialSampler(BooleanCircuit &circuit, const std::vector<ID> &inputs, ID root)
      : circuit(circuit), inputs(inputs), definitions(inputs.size(), none) {
    // Only the way to a solution depends on these draws, not which one it is.
    generator = {0x9e3779b97f4a7c15, 0xbf58476d1ce4e5b9, 0x94d049bb133111eb, 1};
    split(canonical(root));
    define();
    estimate();
    partition();
  }

  /// A uniform solution, or nothing if none is found while evaluating
  /// `budget` gates, which this uses up. The result depends only on `seed`.
  std::optional<std::vector<bool>> sample(std::array<uint64_t, 4> seed,
                                          uint64_t &budget) {
    if (contradiction)
      return std::nullopt;
    generator = seed;
    if (std::all_of(seed.begin(), seed.end(), [](uint64_t w) { return !w; }))
      generator[0] = 1;
    remaining = budget;
    for (Group &group : groups)
      group.filled = 0;
    std::vector<bool> assignment(inputs.size());
    bool solved = std::all_of(
        components.begin(), components.end(),
        [&](const Component &part) { return solve(part, assignment); });
    budget = remaining;
    if (!solved)
      return std::nullopt;
    return assignment;
  }

  /// About how many bits the tests exclude: one trial in 2^loss() passes, for
  /// the part of the relation where that is the rarest.
  double loss() const { return rarest; }

private:
  friend class SplitTrialSampler;
  static constexpr ID none = BooleanCircuit::missing;
  static constexpr size_t blockWords = 8;
  static constexpr size_t lanes = blockWords * 64;
  static constexpr size_t estimateBlocks = 16;
  using Block = std::array<uint64_t, blockWords>;

  struct Gate {
    uint32_t target;
    ID a, b;
  };
  /// Gates in evaluation order, and after which of them each test is known.
  struct Tape {
    std::vector<Gate> gates;
    std::vector<std::pair<size_t, ID>> tests;
  };
  /// Inputs that some tests decide without the rest of their component.
  struct Group : Tape {
    /// The inputs, and the nodes of those that are drawn.
    std::vector<size_t> members;
    std::vector<uint32_t> drawn;
    /// Solutions, one in each of the first `filled` lanes, by member.
    std::vector<Block> pool;
    size_t filled = 0;
  };
  /// Inputs that share no conjunct with others. The tests are those that join
  /// groups, and the inputs in no group are drawn for each trial.
  struct Component : Tape {
    std::vector<size_t> groups, members;
    std::vector<uint32_t> drawn;
  };
  struct Test {
    ID id;
    std::vector<size_t> support;
    double holds = 1;
    bool joins = false;
    size_t cost = 0;
  };

  void split(ID root) {
    std::vector<ID> pending{root};
    std::vector<bool> seen;
    while (!pending.empty()) {
      ID id = pending.back();
      pending.pop_back();
      if (id == 1)
        continue;
      if (id == 0) {
        contradiction = true;
        return;
      }
      if (seen.size() <= id)
        seen.resize(id + 1, false);
      if (seen[id])
        continue;
      seen[id] = true;
      const auto &node = circuit.getNodes()[id / 2];
      // An exclusive or may define an input, but its two halves do not.
      auto choice = complementedChoice(id);
      bool exclusive = choice && choice->high == (choice->low ^ 1);
      if (!(id & 1) && node.opcode == PlanOpcode::And && !exclusive) {
        pending.push_back(node.b);
        pending.push_back(node.a);
      } else
        conjuncts.push_back(id);
    }
  }

  /// A choice s ? t : e. An exclusive or chooses between b and its complement.
  struct Choice {
    ID select, high, low;
  };

  /// The choice whose complement the gate of `id` computes, if it does.
  std::optional<Choice> complementedChoice(ID id) const {
    const auto &nodes = circuit.getNodes();
    const auto &node = nodes[id / 2];
    if (node.opcode != PlanOpcode::And || !(node.a & 1) || !(node.b & 1))
      return std::nullopt;
    const auto &p = nodes[node.a / 2], &q = nodes[node.b / 2];
    if (p.opcode != PlanOpcode::And || q.opcode != PlanOpcode::And)
      return std::nullopt;
    for (auto [select, high] : {std::pair(p.a, p.b), std::pair(p.b, p.a)})
      for (auto [other, low] : {std::pair(q.a, q.b), std::pair(q.b, q.a)})
        if (select == (other ^ 1))
          return Choice{select, high, low};
    return std::nullopt;
  }

  /// `root` with one gate for each choice and its complement. The sums of the
  /// compiler consist of choices, in forms that share no gates, so that only
  /// this shows whether two functions are complements.
  ID canonical(ID root) {
    std::vector<ID> rewritten(circuit.getNodes().size(), none);
    rewritten[0] = 0;
    auto term = [&](ID id) { return rewritten[id / 2] ^ (id & 1); };
    std::vector<uint32_t> pending{root / 2};
    while (!pending.empty()) {
      uint32_t node = pending.back();
      const auto plan = circuit.getNodes()[node];
      if (rewritten[node] == none) {
        if (plan.opcode != PlanOpcode::And) {
          rewritten[node] = node * 2;
        } else if (rewritten[plan.a / 2] == none ||
                   rewritten[plan.b / 2] == none) {
          pending.push_back(plan.a / 2);
          pending.push_back(plan.b / 2);
          continue;
        } else {
          rewritten[node] =
              canonicalGate(circuit.conjunction(term(plan.a), term(plan.b)));
        }
      }
      pending.pop_back();
    }
    return term(root);
  }

  ID canonicalGate(ID gate) {
    auto choice = complementedChoice(gate);
    if (!choice)
      return gate;
    auto [select, high, low] = *choice;
    if (high == (low ^ 1) && high / 2 < select / 2) {
      // s ? t : !t is t ? s : !s.
      std::swap(select, high);
      low = high ^ 1;
    }
    if (select & 1) {
      select ^= 1;
      std::swap(high, low);
    }
    // s ? t : e is the complement of s ? !t : !e.
    ID flip = high & 1;
    ID complement =
        circuit.conjunction(circuit.conjunction(select, high ^ flip) ^ 1,
                            circuit.conjunction(select ^ 1, low ^ flip) ^ 1);
    return complement ^ flip ^ (gate & 1);
  }

  /// Turn conjuncts into definitions of inputs.
  void define() {
    // The work of finding the inputs that may be defined.
    remaining = uint64_t{1} << 26;
    std::vector<bool> known(inputs.size(), false);
    bool learned;
    do {
      std::vector<ID> tests;
      for (ID conjunct : conjuncts)
        if (!remaining || !defineFrom(conjunct))
          tests.push_back(conjunct);
      conjuncts = std::move(tests);
      // With the value of an input, others may be defined too.
      std::vector<bool> fixed(inputs.size(), false), selected = fixed;
      learned = false;
      for (size_t input = 0; input != inputs.size(); ++input)
        if (definitions[input] < 2 && !known[input]) {
          known[input] = selected[input] = learned = true;
          fixed[input] = definitions[input];
        }
      if (!learned)
        break;
      for (ID &definition : definitions)
        if (definition != none && definition > 1)
          definition = canonical(circuit.restrict(definition, fixed, selected));
      tests = std::move(conjuncts);
      conjuncts.clear();
      for (ID test : tests)
        split(canonical(circuit.restrict(test, fixed, selected)));
    } while (!contradiction);
  }

  /// Define an input that changes the value of `conjunct` whatever the others
  /// are: exactly one value of it makes the conjunct true.
  bool defineFrom(ID conjunct) {
    values.resize(circuit.getNodes().size());
    Tape tape;
    begin();
    emit(tape, conjunct, std::vector<bool>(inputs.size(), true));
    std::vector<size_t> support;
    for (size_t input = 0; input != inputs.size(); ++input)
      if (marks[inputs[input] / 2] == epoch) {
        support.push_back(input);
        draw(values[inputs[input] / 2]);
      }
    evaluate(tape);
    Block before = read(conjunct);
    for (size_t input : support) {
      if (definitions[input] != none)
        continue;
      uint32_t node = inputs[input] / 2;
      auto flip = [&] {
        for (uint64_t &word : values[node])
          word = ~word;
      };
      flip();
      evaluate(tape);
      // The conjunct may be the input itself.
      Block after = read(conjunct);
      flip();
      if (!remaining)
        return false;
      bool changes = true;
      for (size_t word = 0; word != blockWords; ++word)
        changes &= after[word] == ~before[word];
      if (!changes)
        continue;
      // The samples only suggest it. The two cofactors prove it.
      std::vector<bool> selected(inputs.size(), false), fixed = selected;
      selected[input] = true;
      ID low = canonical(circuit.restrict(conjunct, fixed, selected));
      fixed[input] = true;
      ID high = canonical(circuit.restrict(conjunct, fixed, selected));
      if (high != (low ^ 1))
        continue;
      // An earlier definition may lead back to the input.
      std::vector<size_t> behind = supportOf({high});
      if (std::binary_search(behind.begin(), behind.end(), input))
        continue;
      definitions[input] = high;
      return true;
    }
    return false;
  }

  /// The inputs that decide `roots`, with those behind each definition.
  std::vector<size_t> supportOf(const std::vector<ID> &roots,
                                size_t *cost = nullptr) {
    std::vector<size_t> result;
    std::vector<ID> pending(roots);
    begin();
    while (!pending.empty()) {
      uint32_t node = pending.back() / 2;
      pending.pop_back();
      if (!mark(node))
        continue;
      const auto &plan = circuit.getNodes()[node];
      if (plan.opcode == PlanOpcode::And) {
        pending.push_back(plan.a);
        pending.push_back(plan.b);
        if (cost)
          ++*cost;
      } else if (plan.opcode == PlanOpcode::RandomBit) {
        result.push_back(plan.b);
        if (definitions[plan.b] != none)
          pending.push_back(definitions[plan.b]);
      }
    }
    std::sort(result.begin(), result.end());
    return result;
  }

  /// Add the gates that `root` needs to `tape` after those already marked, and
  /// mark its inputs. Those in `given` have values, whatever defines them.
  void emit(Tape &tape, ID root, const std::vector<bool> &given) {
    std::vector<std::pair<uint32_t, bool>> pending{{root / 2, false}};
    while (!pending.empty()) {
      auto [node, expanded] = pending.back();
      pending.pop_back();
      const auto &plan = circuit.getNodes()[node];
      if (plan.opcode == PlanOpcode::And) {
        if (expanded)
          tape.gates.push_back({node, plan.a, plan.b});
        else if (mark(node)) {
          pending.push_back({node, true});
          pending.push_back({plan.b / 2, false});
          pending.push_back({plan.a / 2, false});
        }
      } else if (plan.opcode == PlanOpcode::RandomBit &&
                 (given[plan.b] || definitions[plan.b] == none)) {
        mark(node);
      } else if (plan.opcode == PlanOpcode::RandomBit) {
        ID definition = definitions[plan.b];
        if (expanded)
          tape.gates.push_back({node, definition, 1});
        else if (mark(node)) {
          pending.push_back({node, true});
          pending.push_back({definition / 2, false});
        }
      }
    }
  }

  /// How often each test holds when the drawn inputs are uniform.
  void estimate() {
    values.assign(circuit.getNodes().size(), Block{});
    if (contradiction)
      return;
    Tape tape;
    std::vector<uint32_t> drawn;
    for (size_t input = 0; input != inputs.size(); ++input)
      if (definitions[input] == none)
        drawn.push_back(inputs[input] / 2);
    for (ID conjunct : conjuncts) {
      Test test{conjunct, {}};
      test.support = supportOf({conjunct}, &test.cost);
      tests.push_back(std::move(test));
    }
    begin();
    for (const Test &test : tests)
      emit(tape, test.id, std::vector<bool>(inputs.size(), false));
    std::vector<size_t> passed(tests.size());
    for (size_t block = 0; block != estimateBlocks; ++block) {
      for (uint32_t node : drawn)
        draw(values[node]);
      for (const Gate &gate : tape.gates)
        compute(gate);
      for (size_t index = 0; index != tests.size(); ++index)
        for (uint64_t word : read(tests[index].id))
          passed[index] += __builtin_popcountll(word);
    }
    for (size_t index = 0; index != tests.size(); ++index)
      tests[index].holds =
          (passed[index] + 0.5) / (estimateBlocks * lanes + 1.0);
  }

  void partition() {
    if (contradiction)
      return;
    std::vector<size_t> parent(inputs.size());
    for (size_t input = 0; input != parent.size(); ++input)
      parent[input] = input;
    auto find = [&](size_t input) {
      while (parent[input] != input)
        input = parent[input] = parent[parent[input]];
      return input;
    };
    // An input is decided together with those that define it.
    for (size_t input = 0; input != inputs.size(); ++input)
      if (definitions[input] != none)
        for (size_t other : supportOf({definitions[input]}))
          parent[find(other)] = find(input);
    std::stable_sort(
        tests.begin(), tests.end(),
        [](const Test &a, const Test &b) { return a.cost < b.cost; });
    // What the tests of each group cost and how often they all hold, about.
    struct Totals {
      size_t cost = 0;
      double holds = 1;
      bool tested = false;
    };
    std::vector<Totals> totals(inputs.size());
    for (Test &test : tests) {
      if (test.support.empty()) {
        contradiction |= !(read(test.id)[0] & 1);
        continue;
      }
      std::vector<size_t> roots;
      for (size_t input : test.support)
        roots.push_back(find(input));
      std::sort(roots.begin(), roots.end());
      roots.erase(std::unique(roots.begin(), roots.end()), roots.end());
      Totals joined;
      size_t tested = 0;
      for (size_t root : roots) {
        tested += totals[root].tested;
        joined.cost += totals[root].cost;
        joined.holds *= totals[root].holds;
      }
      constexpr size_t muchDearer = 4;
      constexpr double selective = 0.125;
      if ((tested > 1 && test.holds >= 0.5) ||
          (tested && roots.size() > 1 && joined.holds <= selective &&
           test.cost >= muchDearer * joined.cost)) {
        test.joins = true;
        continue;
      }
      for (size_t root : roots)
        parent[root] = roots.front();
      totals[roots.front()] = {joined.cost + test.cost,
                               joined.holds * test.holds, true};
    }

    // The groups, and with the tests that join them the components.
    std::vector<size_t> groupOf(inputs.size(), SIZE_MAX);
    std::vector<bool> grouped(inputs.size());
    for (size_t input = 0; input != inputs.size(); ++input) {
      size_t root = find(input);
      grouped[input] = totals[root].tested;
      if (!grouped[input])
        continue;
      if (groupOf[root] == SIZE_MAX) {
        groupOf[root] = groups.size();
        groups.emplace_back();
      }
      Group &group = groups[groupOf[input] = groupOf[root]];
      group.members.push_back(input);
      if (definitions[input] == none)
        group.drawn.push_back(inputs[input] / 2);
    }
    std::vector<std::vector<const Test *>> groupTests(groups.size());
    for (Test &test : tests) {
      if (test.support.empty())
        continue;
      size_t root = find(test.support.front());
      // Later tests may have made one group of those that it joined.
      if (test.joins)
        test.joins =
            !std::all_of(test.support.begin(), test.support.end(),
                         [&](size_t input) { return find(input) == root; });
      if (!test.joins)
        groupTests[groupOf[test.support.front()]].push_back(&test);
    }
    std::vector<bool> nothing(inputs.size(), false);
    for (size_t index = 0; index != groups.size(); ++index) {
      Group &group = groups[index];
      group.pool.resize(group.members.size());
      rarest = std::max(rarest, lossOf(groupTests[index]));
      begin();
      addTests(group, groupTests[index], nothing);
      for (size_t input : group.members)
        emit(group, inputs[input], nothing);
    }
    for (const Test &test : tests)
      if (test.joins)
        for (size_t input : test.support)
          parent[find(input)] = find(test.support.front());
    std::vector<size_t> componentOf(inputs.size(), SIZE_MAX);
    std::vector<std::vector<const Test *>> componentTests;
    for (size_t input = 0; input != inputs.size(); ++input) {
      size_t &index = componentOf[find(input)];
      if (index == SIZE_MAX) {
        index = components.size();
        components.emplace_back();
        componentTests.emplace_back();
      }
      Component &component = components[index];
      component.members.push_back(input);
      if (grouped[input]) {
        if (groups[groupOf[input]].members.front() == input)
          component.groups.push_back(groupOf[input]);
      } else if (definitions[input] == none) {
        component.drawn.push_back(inputs[input] / 2);
      }
    }
    for (const Test &test : tests)
      if (test.joins)
        componentTests[componentOf[find(test.support.front())]].push_back(
            &test);
    for (size_t index = 0; index != components.size(); ++index) {
      rarest = std::max(rarest, lossOf(componentTests[index]));
      begin();
      addTests(components[index], componentTests[index], grouped);
      for (size_t input : components[index].members)
        emit(components[index], inputs[input], grouped);
    }
  }

  /// The bits that `test` takes from a trial, -log2(holds) to 16 places. The
  /// result selects the kind of trials, so it must not depend on the platform's
  /// library.
  static double lossOf(const Test &test) {
    int exponent = 0;
    uint64_t mantissa =
        uint64_t(std::ldexp(std::frexp(test.holds, &exponent), 32));
    int64_t bits = -int64_t(exponent) << 16;
    // The logarithm of the mantissa, which is in [1/2, 1), bit by bit.
    for (int64_t place = int64_t{1} << 15; place; place /= 2) {
      mantissa = (mantissa * mantissa) >> 32;
      if (mantissa < uint64_t{1} << 31) {
        bits += place;
        mantissa *= 2;
      }
    }
    return double(bits) / (1 << 16);
  }
  static double lossOf(const std::vector<const Test *> &some) {
    double result = 0;
    for (const Test *test : some)
      result += lossOf(*test);
    return result;
  }

  /// An input whose value decides whether a test defines another input.
  std::optional<size_t> splitInput() {
    constexpr size_t maxTests = 4;
    std::vector<bool> fixed(inputs.size(), false), selected = fixed;
    for (size_t index = 0; index != std::min(tests.size(), maxTests); ++index)
      for (size_t input : tests[index].support) {
        if (definitions[input] != none)
          continue;
        // The test changes with `input` where the cofactors differ.
        selected[input] = true;
        ID low = circuit.restrict(tests[index].id, fixed, selected);
        fixed[input] = true;
        ID high = circuit.restrict(tests[index].id, fixed, selected);
        fixed[input] = selected[input] = false;
        std::vector<ID> pending{canonical(circuit.exclusiveOr(low, high))};
        begin();
        while (!pending.empty()) {
          ID id = pending.back();
          pending.pop_back();
          if ((id & 1) && circuit.getNodes()[id / 2].opcode == PlanOpcode::And)
            continue;
          if (!mark(id / 2))
            continue;
          const auto &node = circuit.getNodes()[id / 2];
          if (node.opcode == PlanOpcode::RandomBit &&
              definitions[node.b] == none)
            return node.b;
          if (node.opcode == PlanOpcode::And) {
            pending.push_back(node.b);
            pending.push_back(node.a);
          }
        }
      }
    return std::nullopt;
  }

  /// Add `order` to `tape`, first those that exclude the most for their cost.
  void addTests(Tape &tape, std::vector<const Test *> &order,
                const std::vector<bool> &given) {
    std::stable_sort(order.begin(), order.end(),
                     [](const Test *a, const Test *b) {
                       return (1 - a->holds) * double(b->cost + 1) >
                              (1 - b->holds) * double(a->cost + 1);
                     });
    for (const Test *test : order) {
      emit(tape, test->id, given);
      tape.tests.push_back({tape.gates.size(), test->id});
    }
  }

  /// Find the values of the inputs of `component`: those of the first trial
  /// that passes, where each lane of a block is a trial of its own.
  bool solve(const Component &component, std::vector<bool> &assignment) {
    // The first trial may pass. Do not collect more solutions than needed.
    constexpr size_t growth = 4;
    for (size_t wanted = 1;; wanted = std::min(wanted * growth, lanes)) {
      size_t trials = lanes;
      for (size_t index : component.groups) {
        Group &group = groups[index];
        while (group.filled < wanted) {
          if (!remaining)
            return false;
          fill(group);
        }
        trials = std::min(trials, group.filled);
      }
      for (size_t index : component.groups) {
        Group &group = groups[index];
        for (size_t member = 0; member != group.members.size(); ++member)
          values[inputs[group.members[member]] / 2] = group.pool[member];
        group.filled = 0;
      }
      drawAll(component.drawn);
      Block passed = evaluate(component);
      for (size_t lane = 0; lane != trials; ++lane)
        if (bit(passed, lane)) {
          for (size_t input : component.members)
            assignment[input] = bit(values[inputs[input] / 2], lane);
          return true;
        }
      if (!remaining)
        return false;
    }
  }

  /// Try one block of assignments and add those that satisfy the group to its
  /// pool, in the order of their lanes.
  void fill(Group &group) {
    drawAll(group.drawn);
    Block passed = evaluate(group);
    for (size_t lane = 0; lane != lanes && group.filled != lanes; ++lane)
      if (bit(passed, lane)) {
        for (size_t member = 0; member != group.members.size(); ++member) {
          uint64_t value = bit(values[inputs[group.members[member]] / 2], lane);
          uint64_t &word = group.pool[member][group.filled / 64];
          word &= ~(uint64_t{1} << (group.filled % 64));
          word |= value << (group.filled % 64);
        }
        ++group.filled;
      }
  }

  static bool bit(const Block &block, size_t lane) {
    return (block[lane / 64] >> (lane % 64)) & 1;
  }

  void drawAll(const std::vector<uint32_t> &nodes) {
    for (uint32_t node : nodes)
      draw(values[node]);
    remaining -= std::min<uint64_t>(remaining, nodes.size() + 1);
  }

  /// The lanes that pass every test of `tape`. Without one, gates after the
  /// last failed test keep older values.
  Block evaluate(const Tape &tape) {
    Block passed;
    passed.fill(~uint64_t{0});
    size_t next = 0;
    auto run = [&](size_t end) {
      remaining -= std::min<uint64_t>(remaining, end - next);
      for (; next != end; ++next)
        compute(tape.gates[next]);
    };
    for (auto [end, test] : tape.tests) {
      run(end);
      Block value = read(test);
      uint64_t any = 0;
      for (size_t word = 0; word != blockWords; ++word)
        any |= passed[word] &= value[word];
      if (!any)
        return passed;
    }
    run(tape.gates.size());
    return passed;
  }

  void compute(const Gate &gate) {
    const Block &a = values[gate.a / 2], &b = values[gate.b / 2];
    uint64_t flipA = -uint64_t(gate.a & 1), flipB = -uint64_t(gate.b & 1);
    Block result;
    for (size_t word = 0; word != blockWords; ++word)
      result[word] = (a[word] ^ flipA) & (b[word] ^ flipB);
    values[gate.target] = result;
  }

  Block read(ID id) const {
    Block result = values[id / 2];
    for (uint64_t &word : result)
      word ^= -uint64_t(id & 1);
    return result;
  }

  /// xoshiro256++, which is much faster than the generator of the process.
  static uint64_t next(std::array<uint64_t, 4> &s) {
    auto rotate = [](uint64_t x, int by) {
      return (x << by) | (x >> (64 - by));
    };
    uint64_t result = rotate(s[0] + s[3], 23) + s[0];
    uint64_t shifted = s[1] << 17;
    s[2] ^= s[0];
    s[3] ^= s[1];
    s[1] ^= s[2];
    s[0] ^= s[3];
    s[2] ^= shifted;
    s[3] = rotate(s[3], 45);
    return result;
  }
  void draw(Block &block) {
    for (uint64_t &word : block)
      word = next(generator);
  }

  void begin() {
    ++epoch;
    marks.resize(circuit.getNodes().size(), 0);
  }
  bool mark(uint32_t node) {
    if (marks[node] == epoch)
      return false;
    marks[node] = epoch;
    return true;
  }

  BooleanCircuit &circuit;
  const std::vector<ID> &inputs;
  bool contradiction = false;
  double rarest = 0;
  std::vector<ID> conjuncts;
  /// What each input equals, or none for an input that is drawn. No input
  /// depends on itself through these.
  std::vector<ID> definitions;
  std::vector<Test> tests;
  std::vector<Group> groups;
  std::vector<Component> components;
  std::vector<Block> values;
  std::array<uint64_t, 4> generator{};
  uint64_t remaining = 0;
  std::vector<uint32_t> marks;
  uint32_t epoch = 0;
};

/// Trials that first choose the values of some inputs. Each branch has its own
/// definitions, so its solutions are among the 2^n values of its n other
/// inputs. Choosing a branch in proportion to 2^n and then one of these values
/// makes every candidate equally likely, and after a failure both are chosen
/// anew.
class SplitTrialSampler {
  using BooleanCircuit = random::BooleanCircuit;
  using PlanOpcode = random::PlanOpcode;
  using ID = BooleanCircuit::ID;

public:
  SplitTrialSampler(const BooleanCircuit &circuit, size_t inputs, ID root)
      : inputCount(inputs) {
    std::vector<std::unique_ptr<Branch>> pending;
    pending.push_back(std::make_unique<Branch>(circuit, inputs, root));
    size_t nodes = 0;
    while (!pending.empty()) {
      auto branch = std::move(pending.back());
      pending.pop_back();
      TrialSampler &trials = *branch->trials;
      if (trials.contradiction)
        continue;
      std::optional<size_t> input;
      if (branch->loss() > enough &&
          branches.size() + pending.size() < maxBranches && nodes < maxNodes)
        input = trials.splitInput();
      if (!input) {
        rarest = std::max(rarest, branch->loss());
        branches.push_back(std::move(branch));
        continue;
      }
      const std::vector<bool> selected = only(*input, true);
      for (bool value : {false, true}) {
        ID literal = branch->inputs[*input] ^ ID(!value);
        ID half = branch->circuit.conjunction(
            branch->circuit.restrict(branch->root, only(*input, value),
                                     selected),
            literal);
        pending.push_back(
            std::make_unique<Branch>(branch->circuit, inputs, half));
        nodes += pending.back()->circuit.getNodes().size();
      }
    }
    for (auto &branch : branches) {
      branch->prepare();
      mostFree = std::max(mostFree, branch->drawn.size());
    }
  }

  double loss() const { return rarest; }

  /// Like TrialSampler::sample().
  std::optional<std::vector<bool>> sample(std::array<uint64_t, 4> seed,
                                          uint64_t &budget) {
    if (branches.empty())
      return std::nullopt;
    if (std::all_of(seed.begin(), seed.end(), [](uint64_t w) { return !w; }))
      seed[0] = 1;
    // The branches draw from generators of their own.
    auto derive = [&] {
      std::array<uint64_t, 4> result;
      for (uint64_t &word : result)
        word = TrialSampler::next(seed);
      result[0] |= 1;
      return result;
    };
    for (auto &branch : branches) {
      branch->trials->generator = derive();
      branch->lane = TrialSampler::lanes;
    }
    Choices choices{derive()};
    while (budget) {
      Branch &branch = *branches[choices.below(branches.size())];
      if (!choices.zeros(mostFree - branch.drawn.size()))
        continue;
      if (branch.lane == TrialSampler::lanes) {
        branch.trials->remaining = budget;
        branch.trials->drawAll(branch.drawn);
        branch.passed = branch.trials->evaluate(branch.tape);
        budget = branch.trials->remaining;
        branch.lane = 0;
      }
      size_t lane = branch.lane++;
      if (!TrialSampler::bit(branch.passed, lane))
        continue;
      std::vector<bool> result(inputCount);
      for (size_t input = 0; input != inputCount; ++input)
        result[input] = TrialSampler::bit(
            branch.trials->values[branch.inputs[input] / 2], lane);
      return result;
    }
    return std::nullopt;
  }

private:
  static constexpr size_t maxBranches = 96;
  static constexpr size_t maxNodes = size_t{1} << 21;
  /// A trial in this many bits passes soon enough.
  static constexpr double enough = 12;

  struct Branch {
    /// Copies the gates that `from` needs, so that no branch has those of the
    /// others.
    Branch(const BooleanCircuit &source, size_t count, ID from) {
      for (size_t input = 0; input != count; ++input)
        inputs.push_back(
            circuit.input(PlanOpcode::RandomBit, 0, uint32_t(input)));
      std::vector<ID> copied(source.getNodes().size(), BooleanCircuit::missing);
      copied[0] = 0;
      std::vector<uint32_t> pending{from / 2};
      while (!pending.empty()) {
        uint32_t node = pending.back();
        const auto &plan = source.getNodes()[node];
        if (copied[node] == BooleanCircuit::missing) {
          if (plan.opcode == PlanOpcode::RandomBit) {
            copied[node] = inputs[plan.b];
          } else if (copied[plan.a / 2] == BooleanCircuit::missing ||
                     copied[plan.b / 2] == BooleanCircuit::missing) {
            pending.push_back(plan.a / 2);
            pending.push_back(plan.b / 2);
            continue;
          } else {
            copied[node] =
                circuit.conjunction(copied[plan.a / 2] ^ (plan.a & 1),
                                    copied[plan.b / 2] ^ (plan.b & 1));
          }
        }
        pending.pop_back();
      }
      root = copied[from / 2] ^ (from & 1);
      trials = std::make_unique<TrialSampler>(circuit, inputs, root);
    }

    double loss() const {
      double result = 0;
      for (const TrialSampler::Test &test : trials->tests)
        result += TrialSampler::lossOf(test);
      return result;
    }

    void prepare() {
      std::vector<const TrialSampler::Test *> tests;
      for (const TrialSampler::Test &test : trials->tests)
        tests.push_back(&test);
      const std::vector<bool> nothing(inputs.size(), false);
      trials->begin();
      trials->addTests(tape, tests, nothing);
      for (ID input : inputs)
        trials->emit(tape, input, nothing);
      for (size_t input = 0; input != inputs.size(); ++input)
        if (trials->definitions[input] == TrialSampler::none)
          drawn.push_back(inputs[input] / 2);
      trials->values.resize(circuit.getNodes().size());
    }

    BooleanCircuit circuit;
    std::vector<ID> inputs;
    ID root = 0;
    std::unique_ptr<TrialSampler> trials;
    TrialSampler::Tape tape;
    std::vector<uint32_t> drawn;
    /// The candidates of the last block, which are used one after the other.
    TrialSampler::Block passed{};
    size_t lane = TrialSampler::lanes;
  };

  /// Random choices between the branches.
  struct Choices {
    std::array<uint64_t, 4> state;
    uint64_t next() { return TrialSampler::next(state); }
    size_t below(size_t count) {
      uint64_t limit = UINT64_MAX - UINT64_MAX % count;
      for (;;)
        if (uint64_t value = next(); value < limit)
          return size_t(value % count);
    }
    /// True once in 2^count.
    bool zeros(size_t count) {
      for (; count >= 64; count -= 64)
        if (next())
          return false;
      return !count || !(next() >> (64 - count));
    }
  };

  std::vector<bool> only(size_t input, bool value) const {
    std::vector<bool> result(inputCount, false);
    result[input] = value;
    return result;
  }

  size_t inputCount;
  std::vector<std::unique_ptr<Branch>> branches;
  size_t mostFree = 0;
  double rarest = 0;
};

/// The kind of trials that suits a relation.
class RelationTrials {
public:
  RelationTrials(random::BooleanCircuit &circuit,
                 const std::vector<random::BooleanCircuit::ID> &inputs,
                 random::BooleanCircuit::ID root)
      : whole(circuit, inputs, root) {
    // Splitting builds a circuit for each branch.
    constexpr double seldom = 20;
    if (whole.loss() <= seldom)
      return;
    split.emplace(circuit, inputs.size(), root);
    if (split->loss() >= whole.loss() / 2)
      split.reset();
  }

  /// Like TrialSampler::sample().
  std::optional<std::vector<bool>> sample(std::array<uint64_t, 4> seed,
                                          uint64_t &budget) {
    return split ? split->sample(seed, budget) : whole.sample(seed, budget);
  }

private:
  TrialSampler whole;
  std::optional<SplitTrialSampler> split;
};

/// A uniform choice from the projection of a relation onto the inputs `kept`,
/// whose other inputs are undefined in the result. `completions` counts the
/// solutions that have the kept inputs of its argument, or returns nothing to
/// end the search. `budget` limits only the trials of whole solutions.
///
/// Two kinds of trials take turns, and each accepts every value of the
/// projection equally often. One draws a value and accepts it if it can be
/// completed. The other draws a solution, whose value is as likely as it has
/// completions, and accepts it once in that number of times.
template <typename Completions>
std::optional<std::vector<bool>>
sampleProjection(RelationTrials &trials, const std::vector<bool> &kept,
                 uint64_t budget, Completions &&completions,
                 talos_rt_random_state_v1 &state) {
  for (;;) {
    std::vector<bool> value(kept.size());
    uint64_t word = 0;
    for (size_t input = 0, drawn = 0; input != kept.size(); ++input) {
      if (!kept[input])
        continue;
      if (drawn++ % 64 == 0)
        word = talos_rt_v1_random_state_next64(&state);
      value[input] = word & 1;
      word >>= 1;
    }
    std::optional<ModelCount> count = completions(value);
    if (!count)
      return std::nullopt;
    if (!count->zero())
      return value;
    if (!budget)
      continue;
    std::array<uint64_t, 4> seed;
    for (uint64_t &part : seed)
      part = talos_rt_v1_random_state_next64(&state);
    auto solution = trials.sample(seed, budget);
    if (!solution)
      continue;
    count = completions(*solution);
    if (!count)
      return std::nullopt;
    if (ModelCount::randomBelow(*count, state).zero())
      return solution;
  }
}

} // namespace talos::runtime

#endif // TALOS_RUNTIME_LIB_RANDTRIALSAMPLER_H

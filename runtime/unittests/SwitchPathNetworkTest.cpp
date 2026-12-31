//===- SwitchPathNetworkTest.cpp - Switches behind module paths -*- C++ -*-===//
//
// Networks of cells, each a two-way switch with a module path in both
// directions (IEEE 1800-2023 28.8, 30.6), one net per bit.
//
//===----------------------------------------------------------------------===//

#include "../lib/DesignBytecodeImage.h"
#include "../lib/DesignBytecodeNets.h"
#include "../lib/RuntimeInternal.h"

#include "gtest/gtest.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

using namespace talos::designbytecode;

namespace {

struct Cell {
  uint32_t from, to;
  uint64_t delay;
};

/// Nets 0 to `nets` - 1 with one driver on net 0.
class CellNetwork {
public:
  static constexpr uint64_t driverBit = 63;
  static constexpr uint32_t trireg = 9;

  CellNetwork(uint32_t nets, std::vector<Cell> list, bool charge = false)
      : cells(std::move(list)), bytes((nets + 1 + cells.size()) * 32) {
    // The order of the connections in an image.
    for (Cell &cell : cells)
      if (cell.from > cell.to)
        std::swap(cell.from, cell.to);
    std::stable_sort(cells.begin(), cells.end(),
                     [](const Cell &a, const Cell &b) {
                       return std::tie(a.from, a.to) < std::tie(b.from, b.to);
                     });
    // The large strength and the resolution of a trireg.
    uint32_t kind = charge ? 2u | 64u | 384u : 0;
    for (uint32_t net = 0; net != nets; ++net)
      describe(net, kNetStateDescriptor, 1u | (net == 0 ? kind : 0), net,
               /*target=*/UINT64_MAX);
    describe(nets, kDriverStateDescriptor, 1u | (charge ? 2u | 8192u : 0),
             driverBit, 0);
    uint64_t connectivity = (nets + 1) * 32;
    for (size_t i = 0; i != cells.size(); ++i) {
      uint64_t record = connectivity + i * 32;
      write(record, uint64_t{cells[i].from});
      write(record + 8, uint64_t{cells[i].to});
      write(record + 16, uint64_t{1});
      bytes[record + 24] = charge && cells[i].from == 0 ? trireg : 0;
      bytes[record + 25] = charge && cells[i].to == 0 ? trireg : 0;
      bytes[record + 26] = 8; // a two-way switch
      write(record + 28, static_cast<uint32_t>(i + 1));
    }
    image.data = bytes.data();
    image.size = bytes.size();
    image.stateDescriptorCount = nets + 1;
    image.connectivity = connectivity;
    image.connectivityCount = cells.size();
    image.stateBitCount = driverBit + 1;
    EXPECT_TRUE(validateImage(image));

    execution.version = TALOS_RT_VERSION;
    execution.state_bit_count = driverBit + 1;
    talos_rt_context *created = nullptr;
    EXPECT_EQ(talos_rt_v1_context_create_for_design(&execution, &created),
              TALOS_RT_OK);
    context.reset(created);
    for (uint32_t net = 0; net != nets; ++net)
      EXPECT_EQ(
          talos_rt_v1_native_state_register_static(created, net + 1, net, 1),
          TALOS_RT_OK);
    EXPECT_EQ(talos_rt_v1_native_state_register_static(created, nets + 1,
                                                       driverBit, 1),
              TALOS_RT_OK);
    created->designBytecodeImage = image;
    for (size_t i = 0; i != cells.size(); ++i) {
      const Cell &cell = cells[i];
      addPath(i, 2 * i + 1, cell.from, cell.to, cell.delay);
      addPath(i, 2 * i + 2, cell.to, cell.from, cell.delay);
    }
  }

  /// Gives the driver a value: 0, 1, x or z.
  bool drive(uint64_t time, char symbol) {
    context->schedulerTime = time;
    set(context->stateValue, symbol == '1' || symbol == 'z');
    set(context->stateUnknown, symbol == 'x' || symbol == 'z');
    bool changed = false;
    return resolveDrivenNets(image, context.get(), driverBit, driverBit + 1,
                             changed);
  }

  /// Lets all waiting changes take place.
  void settle() {
    EXPECT_EQ(talos_rt_v1_scheduler_run(context.get()), TALOS_RT_OK);
  }

  char net(uint32_t index) const {
    bool value = context->stateValue[0] >> index & 1;
    bool unknown = context->stateUnknown[0] >> index & 1;
    return unknown ? (value ? 'z' : 'x') : (value ? '1' : '0');
  }

  const PathSwitchNetwork &network() const {
    return *context->netAliases.passComponents.begin()->second.paths;
  }

  struct Destroy {
    void operator()(talos_rt_context *context) const {
      talos_rt_v1_context_destroy(context);
    }
  };

private:
  template <typename T> void write(uint64_t offset, T value) {
    std::memcpy(bytes.data() + offset, &value, sizeof(value));
  }

  void describe(uint32_t index, uint32_t kind, uint32_t flags, uint64_t offset,
                uint64_t target) {
    write(index * 32, kind);
    write(index * 32 + 4, flags);
    write(index * 32 + 8, offset);
    write(index * 32 + 16, target);
    write(index * 32 + 24, uint64_t{1});
  }

  template <typename Plane> static void set(Plane &plane, bool value) {
    uint64_t mask = uint64_t{1} << driverBit;
    uint64_t word = plane[0];
    plane[0] = value ? word | mask : word & ~mask;
  }

  void addPath(uint64_t module, uint64_t site, uint32_t from, uint32_t to,
               uint64_t delay) {
    uint64_t input = talos_rt_v1_native_state_static_handle(from + 1);
    uint64_t output = talos_rt_v1_native_state_static_handle(to + 1);
    // The terminal of the switch at the output.
    talos_rt_path_source_v1 source{output, module + 1, 0, 0, 1};
    uint64_t zero = 0, one = 1;
    std::array<uint64_t, 12> delays;
    delays.fill(delay);
    EXPECT_EQ(talos_rt_v1_scheduler_procedural_path_register(
                  context.get(), output, 1, site, 0, 1,
                  TALOS_RT_PATH_NET | TALOS_RT_PROCEDURAL_PATH_FULL, 0, 0,
                  nullptr, 0, 0, 1, &input, &zero, &one, &zero, delays.data(),
                  delays.data(), delays.data(), 1, &source, module),
              TALOS_RT_OK);
  }

  std::vector<Cell> cells;
  std::vector<uint8_t> bytes;
  Image image{};
  // The context keeps pointers to these, so it goes first.
  talos_rt_execution_descriptor_v1 execution{};

public:
  std::unique_ptr<talos_rt_context, Destroy> context;
};

// A drive that comes back over a ring of cells is no second drive, so the ring
// lets go when its driver does (28.8, 30.6).
TEST(SwitchPathNetwork, RingFollowsAndReleases) {
  for (uint32_t size : {2, 3, 5}) {
    SCOPED_TRACE(size);
    std::vector<Cell> ring;
    for (uint32_t net = 0; net != size; ++net)
      ring.push_back({net, (net + 1) % size, 2 + net});
    CellNetwork cells(size, ring);
    uint64_t time = 0;
    for (char symbol : {'0', '1', 'z', '0', 'x', '1', 'z'}) {
      ASSERT_TRUE(cells.drive(time += 100, symbol));
      cells.settle();
      EXPECT_LT(cells.context->schedulerTime, time + 100);
      for (uint32_t net = 0; net != size; ++net)
        EXPECT_EQ(cells.net(net), symbol) << net;
    }
  }
}

// Each net takes a change after the delay of the shortest way to it.
TEST(SwitchPathNetwork, ChainAddsDelays) {
  CellNetwork cells(4, {{0, 1, 3}, {1, 2, 4}, {2, 3, 5}});
  ASSERT_TRUE(cells.drive(0, '0'));
  cells.settle();
  ASSERT_TRUE(cells.drive(100, '1'));
  EXPECT_EQ(cells.net(0), '1');
  EXPECT_EQ(cells.net(1), '0');
  cells.settle();
  EXPECT_EQ(cells.net(3), '1');
  EXPECT_EQ(cells.context->schedulerTime, 112u);
}

// Cells side by side give a number of routes that grows with their square, and
// with a power of it behind the next cells. A record keeps only those that can
// make a difference.
TEST(SwitchPathNetwork, ParallelCellsShareRecords) {
  auto largest = [](uint32_t width) {
    std::vector<Cell> parallel;
    for (uint32_t net = 0; net != 3; ++net)
      for (uint32_t cell = 0; cell != width; ++cell)
        parallel.push_back({net, net + 1, 2});
    CellNetwork cells(4, parallel);
    EXPECT_TRUE(cells.drive(0, '1'));
    cells.settle();
    EXPECT_EQ(cells.net(3), '1');
    size_t size = 0;
    for (const PathSwitchNetwork::Output &output : cells.network().outputs)
      size = std::max(size, output.visible->nodes.size());
    return size;
  };
  EXPECT_EQ(largest(4), largest(8));
}

// The charge of a trireg drives the other nets when the driver lets go (6.6.4,
// 28.15.2), and a new drive replaces it.
TEST(SwitchPathNetwork, ChargePassesThroughCells) {
  CellNetwork cells(3, {{0, 1, 2}, {1, 2, 3}, {2, 0, 4}}, /*charge=*/true);
  uint64_t time = 0;
  for (char symbol : {'0', '1'}) {
    ASSERT_TRUE(cells.drive(time += 100, symbol));
    cells.settle();
    ASSERT_TRUE(cells.drive(time += 100, 'z'));
    cells.settle();
    for (uint32_t net = 0; net != 3; ++net)
      EXPECT_EQ(cells.net(net), symbol) << net;
  }
}

// The routes through a mesh have no useful bound. The simulation ends with an
// error that names a net.
TEST(SwitchPathNetwork, MeshLimit) {
  auto mesh = [](uint32_t size) {
    std::vector<Cell> cells;
    for (uint32_t from = 0; from != size; ++from)
      for (uint32_t to = from + 1; to != size; ++to)
        cells.push_back({from, to, 3});
    return cells;
  };
  CellNetwork small(5, mesh(5));
  ASSERT_TRUE(small.drive(0, '1'));
  small.settle();
  EXPECT_EQ(small.net(4), '1');

  CellNetwork large(10, mesh(10));
  std::string texts;
  std::vector<uint64_t> offsets;
  std::vector<uint32_t> names;
  for (uint32_t net = 0; net != 10; ++net) {
    offsets.push_back(net);
    names.push_back(texts.size());
    texts += "top.n" + std::to_string(net) + '\0';
  }
  ASSERT_EQ(talos_rt_v1_context_set_net_names(large.context.get(),
                                              offsets.data(), names.data(),
                                              texts.data(), names.size()),
            TALOS_RT_OK);
  if (large.drive(0, '1'))
    EXPECT_EQ(talos_rt_v1_scheduler_run(large.context.get()),
              TALOS_RT_OUT_OF_RESOURCES);
  EXPECT_EQ(large.context->schedulerStatus, TALOS_RT_OUT_OF_RESOURCES);
  talos_rt_buffer_v1 message{};
  ASSERT_EQ(talos_rt_v1_last_error(large.context.get(), &message), TALOS_RT_OK);
  std::string error(reinterpret_cast<const char *>(message.data), message.size);
  talos_rt_v1_buffer_release(&message);
  EXPECT_EQ(error.rfind("net 'top.n", 0), 0u) << error;
  EXPECT_NE(error.find("' is reached by too many routes through switches with "
                       "delays"),
            std::string::npos)
      << error;
}

// Parallel branches that differ only in the resolution rule of a private net
// (wand vs wire) are not equivalent and all must be retained (28.12.4, 30.6).
TEST(SwitchPathNetwork, DistinctResolutionBranchesNotDropped) {
  // Nets: 0,1 = wand, 2 = wire, 3 = x, 4 = y. Drivers: 5 = constant 0 on 0..2,
  // 6 = variable a on 0..2 (3 bits each -> 6 driver bits total).
  constexpr uint32_t nets = 5;
  constexpr uint64_t constBase = 16;
  constexpr uint64_t varBase = 24;
  constexpr uint64_t bitCount = 64;
  struct Edge {
    uint32_t from, to;
    uint32_t id;
  };
  std::vector<Edge> edges = {{0, 3, 1}, {1, 3, 2}, {2, 3, 3}, {3, 4, 4}};
  uint32_t descCount = nets + 6;
  std::vector<uint8_t> bytes((descCount + edges.size()) * 32);
  auto write = [&](uint64_t offset, auto value) {
    std::memcpy(bytes.data() + offset, &value, sizeof(value));
  };
  auto describe = [&](uint32_t index, uint32_t kind, uint32_t flags,
                      uint64_t offset, uint64_t target) {
    write(index * 32, kind);
    write(index * 32 + 4, flags);
    write(index * 32 + 8, offset);
    write(index * 32 + 16, target);
    write(index * 32 + 24, uint64_t{1});
  };
  // Resolution 3 = wand (bits 1..2 -> 3 << 1 = 6 for both net and driver).
  constexpr uint32_t wandFlag = 3u << 1;
  describe(0, kNetStateDescriptor, 1u | wandFlag, 0, UINT64_MAX);
  describe(1, kNetStateDescriptor, 1u | wandFlag, 1, UINT64_MAX);
  describe(2, kNetStateDescriptor, 1u, 2, UINT64_MAX);
  describe(3, kNetStateDescriptor, 1u, 3, UINT64_MAX);
  describe(4, kNetStateDescriptor, 1u, 4, UINT64_MAX);
  for (uint32_t i = 0; i != 3; ++i) {
    uint32_t flag = 1u | (i < 2 ? wandFlag : 0u);
    describe(nets + i, kDriverStateDescriptor, flag, constBase + i, i);
    describe(nets + 3 + i, kDriverStateDescriptor, flag, varBase + i, i);
  }
  uint64_t connectivity = descCount * 32;
  for (size_t i = 0; i != edges.size(); ++i) {
    uint64_t rec = connectivity + i * 32;
    write(rec, uint64_t{edges[i].from});
    write(rec + 8, uint64_t{edges[i].to});
    write(rec + 16, uint64_t{1});
    bytes[rec + 24] = edges[i].from < 2 ? 3 : 0;
    bytes[rec + 25] = 0;
    bytes[rec + 26] = 10; // directed from lower net to higher net
    write(rec + 28, edges[i].id);
  }
  Image image{};
  image.data = bytes.data();
  image.size = bytes.size();
  image.stateDescriptorCount = descCount;
  image.connectivity = connectivity;
  image.connectivityCount = edges.size();
  image.stateBitCount = bitCount;
  ASSERT_TRUE(validateImage(image));

  talos_rt_execution_descriptor_v1 execution{};
  execution.version = TALOS_RT_VERSION;
  execution.state_bit_count = bitCount;
  talos_rt_context *created = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &created),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, CellNetwork::Destroy> context(created);
  for (uint32_t net = 0; net != nets; ++net)
    ASSERT_EQ(
        talos_rt_v1_native_state_register_static(created, net + 1, net, 1),
        TALOS_RT_OK);
  ASSERT_EQ(
      talos_rt_v1_native_state_register_static(created, nets + 1, varBase, 3),
      TALOS_RT_OK);
  created->designBytecodeImage = image;
  auto addPath = [&](uint64_t module, uint64_t site, uint64_t input,
                     uint64_t output, uint32_t control, uint64_t delay) {
    talos_rt_path_source_v1 source{output, control, 0, 0, 1};
    uint64_t zero = 0, one = 1;
    std::array<uint64_t, 12> delays;
    delays.fill(delay);
    ASSERT_EQ(talos_rt_v1_scheduler_procedural_path_register(
                  created, output, 1, site, 0, 1,
                  TALOS_RT_PATH_NET | TALOS_RT_PROCEDURAL_PATH_FULL, 0, 0,
                  nullptr, 0, 0, 1, &input, &zero, &one, &zero, delays.data(),
                  delays.data(), delays.data(), 1, &source, module),
              TALOS_RT_OK);
  };
  uint64_t varHandle = talos_rt_v1_native_state_static_handle(nets + 1);
  uint64_t xHandle = talos_rt_v1_native_state_static_handle(4);
  uint64_t yHandle = talos_rt_v1_native_state_static_handle(5);
  addPath(0, 1, varHandle, xHandle, 1, 3);
  addPath(1, 2, varHandle, xHandle, 2, 3);
  addPath(2, 3, varHandle, xHandle, 3, 3);
  addPath(3, 4, xHandle, yHandle, 4, 4);

  auto setBits = [&](uint64_t base, uint64_t val, uint64_t unk) {
    for (uint64_t i = 0; i != 3; ++i) {
      uint64_t mask = uint64_t{1} << (base + i);
      created->stateValue[0] = val ? (created->stateValue[0] | mask)
                                   : (created->stateValue[0] & ~mask);
      created->stateUnknown[0] = unk ? (created->stateUnknown[0] | mask)
                                     : (created->stateUnknown[0] & ~mask);
    }
  };
  auto netChar = [&](uint32_t idx) {
    bool v = (created->stateValue[0] >> idx) & 1;
    bool u = (created->stateUnknown[0] >> idx) & 1;
    return u ? (v ? 'z' : 'x') : (v ? '1' : '0');
  };
  setBits(constBase, 0, 0);
  setBits(varBase, 0, 0);
  bool changed = false;
  created->schedulerTime = 0;
  ASSERT_TRUE(
      resolveDrivenNets(image, created, constBase, constBase + 3, changed));
  ASSERT_TRUE(resolveDrivenNets(image, created, varBase, varBase + 3, changed));
  ASSERT_EQ(talos_rt_v1_scheduler_run(created), TALOS_RT_OK);
  EXPECT_EQ(netChar(3), '0');
  EXPECT_EQ(netChar(4), '0');

  created->schedulerTime = 20;
  setBits(varBase, 1, 0);
  uint8_t allThree = 7, none = 0;
  uint64_t seq = 0;
  ASSERT_TRUE(talos_rt_publish_signal_transition_batch_unlocked(
      created, varHandle, 3, &allThree, &allThree, &none, 0, &seq, nullptr,
      nullptr, nullptr, nullptr, &allThree));
  ASSERT_TRUE(resolveDrivenNets(image, created, varBase, varBase + 3, changed));
  ASSERT_EQ(talos_rt_v1_scheduler_run(created), TALOS_RT_OK);
  EXPECT_EQ(netChar(3), 'x');
  EXPECT_EQ(netChar(4), 'x');
  EXPECT_EQ(created->schedulerTime, 27u);
}

// Merging equal subgraphs during route collection keeps a long shared switch
// prefix behind many parallel cells well within the default route limit.
TEST(SwitchPathNetwork, SharedPrefixParallelCells) {
  constexpr uint32_t prefix = 120;
  constexpr uint32_t parallel = 72;
  constexpr uint32_t netB = prefix + 1;
  constexpr uint32_t netY = prefix + 2;
  constexpr uint32_t nets = prefix + 3;
  constexpr uint64_t driverBit = nets;
  constexpr uint64_t bitCount = driverBit + 1;

  struct Edge {
    uint32_t from, to, id;
  };
  std::vector<Edge> edges;
  edges.reserve(prefix + parallel + 1);
  for (uint32_t i = 0; i != prefix; ++i)
    edges.push_back({i, i + 1, i + 1});
  for (uint32_t i = 0; i != parallel; ++i)
    edges.push_back({prefix, netB, prefix + i + 1});
  edges.push_back({netB, netY, prefix + parallel + 1});

  uint32_t descCount = nets + 1;
  std::vector<uint8_t> bytes((descCount + edges.size()) * 32);
  auto write = [&](uint64_t offset, auto value) {
    std::memcpy(bytes.data() + offset, &value, sizeof(value));
  };
  auto describe = [&](uint32_t index, uint32_t kind, uint32_t flags,
                      uint64_t offset, uint64_t target) {
    write(index * 32, kind);
    write(index * 32 + 4, flags);
    write(index * 32 + 8, offset);
    write(index * 32 + 16, target);
    write(index * 32 + 24, uint64_t{1});
  };
  for (uint32_t net = 0; net != nets; ++net)
    describe(net, kNetStateDescriptor, 1u, net, UINT64_MAX);
  describe(nets, kDriverStateDescriptor, 1u, driverBit, 0);
  uint64_t connectivity = descCount * 32;
  for (size_t i = 0; i != edges.size(); ++i) {
    uint64_t rec = connectivity + i * 32;
    write(rec, uint64_t{edges[i].from});
    write(rec + 8, uint64_t{edges[i].to});
    write(rec + 16, uint64_t{1});
    bytes[rec + 24] = 0;
    bytes[rec + 25] = 0;
    bytes[rec + 26] = 10; // directed from lower net to higher net
    write(rec + 28, edges[i].id);
  }
  Image image{};
  image.data = bytes.data();
  image.size = bytes.size();
  image.stateDescriptorCount = descCount;
  image.connectivity = connectivity;
  image.connectivityCount = edges.size();
  image.stateBitCount = bitCount;
  ASSERT_TRUE(validateImage(image));

  talos_rt_execution_descriptor_v1 execution{};
  execution.version = TALOS_RT_VERSION;
  execution.state_bit_count = bitCount;
  talos_rt_context *created = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &created),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, CellNetwork::Destroy> context(created);
  for (uint32_t net = 0; net != nets; ++net)
    ASSERT_EQ(
        talos_rt_v1_native_state_register_static(created, net + 1, net, 1),
        TALOS_RT_OK);
  ASSERT_EQ(
      talos_rt_v1_native_state_register_static(created, nets + 1, driverBit, 1),
      TALOS_RT_OK);
  created->designBytecodeImage = image;
  auto addPath = [&](uint64_t module, uint64_t site, uint32_t from, uint32_t to,
                     uint32_t control, uint64_t delay) {
    uint64_t input = talos_rt_v1_native_state_static_handle(from + 1);
    uint64_t output = talos_rt_v1_native_state_static_handle(to + 1);
    talos_rt_path_source_v1 source{output, control, 0, 0, 1};
    uint64_t zero = 0, one = 1;
    std::array<uint64_t, 12> delays;
    delays.fill(delay);
    ASSERT_EQ(talos_rt_v1_scheduler_procedural_path_register(
                  created, output, 1, site, 0, 1,
                  TALOS_RT_PATH_NET | TALOS_RT_PROCEDURAL_PATH_FULL, 0, 0,
                  nullptr, 0, 0, 1, &input, &zero, &one, &zero, delays.data(),
                  delays.data(), delays.data(), 1, &source, module),
              TALOS_RT_OK);
  };
  for (uint32_t i = 0; i != parallel; ++i)
    addPath(i, i + 1, prefix, netB, prefix + i + 1, 2);
  addPath(parallel, parallel + 1, netB, netY, prefix + parallel + 1, 3);

  auto setDriver = [&](bool val, bool unk) {
    uint64_t word = driverBit / 64, bit = driverBit % 64;
    uint64_t mask = uint64_t{1} << bit;
    created->stateValue[word] = val ? (created->stateValue[word] | mask)
                                    : (created->stateValue[word] & ~mask);
    created->stateUnknown[word] = unk ? (created->stateUnknown[word] | mask)
                                      : (created->stateUnknown[word] & ~mask);
  };
  auto netChar = [&](uint32_t idx) {
    bool v = (created->stateValue[idx / 64] >> (idx % 64)) & 1;
    bool u = (created->stateUnknown[idx / 64] >> (idx % 64)) & 1;
    return u ? (v ? 'z' : 'x') : (v ? '1' : '0');
  };

  bool changed = false;
  created->schedulerTime = 0;
  setDriver(false, false);
  ASSERT_TRUE(
      resolveDrivenNets(image, created, driverBit, driverBit + 1, changed));
  ASSERT_EQ(talos_rt_v1_scheduler_run(created), TALOS_RT_OK);
  EXPECT_EQ(netChar(netY), '0');

  created->schedulerTime = 20;
  setDriver(true, false);
  ASSERT_TRUE(
      resolveDrivenNets(image, created, driverBit, driverBit + 1, changed));
  ASSERT_EQ(talos_rt_v1_scheduler_run(created), TALOS_RT_OK);
  EXPECT_EQ(netChar(netY), '1');
  EXPECT_EQ(created->schedulerTime, 25u);

  size_t maxEntries = 0;
  const auto &net = *created->netAliases.passComponents.begin()->second.paths;
  for (const PathSwitchNetwork::Output &output : net.outputs)
    if (output.visible)
      maxEntries = std::max(maxEntries, output.visible->nodes.size() +
                                            output.visible->links.size());
  EXPECT_LT(maxEntries, 500u);
}

// A unidirectional MOS resolves its source (wired rule and stored charge)
// before driving its output, and an uncertain bidirectional switch to a trireg
// preserves a matching stored charge (6.6.4, 28.7, 28.8, 28.12-28.15).
TEST(SwitchPathNetwork, SourceResolvesBeforeMosAndCharge) {
  // Nets:
  //   0 = wand w (drivers 1, a) -> nmos -> 1 = wor y (path delay 4)
  //   2 = trireg (large) s (driver e ? 1 : z) -> nmos -> 3 = wire y2 (weak0)
  //                                           -> rnmos -> 4 = wire r2 (weak0)
  constexpr uint32_t nets = 5;
  constexpr uint64_t drvW1 = 16;
  constexpr uint64_t drvWa = 17;
  constexpr uint64_t drvS = 18;
  constexpr uint64_t drvY2Weak = 19;
  constexpr uint64_t drvR2Weak = 20;
  constexpr uint64_t bitCount = 64;
  struct Edge {
    uint32_t from, to;
    uint8_t rFrom, rTo, kind;
    uint32_t id;
  };
  // Kinds of a controlled MOS switch from the lower to the higher net:
  // 42 = nonresistive, 58 = resistive.
  std::vector<Edge> edges = {
      {0, 1, 3, 4, 42, 1},
      {2, 3, 9, 0, 42, 2},
      {2, 4, 9, 0, 58, 3},
  };
  uint32_t descCount = nets + 5;
  std::vector<uint8_t> bytes((descCount + edges.size()) * 32);
  auto write = [&](uint64_t offset, auto value) {
    std::memcpy(bytes.data() + offset, &value, sizeof(value));
  };
  auto describe = [&](uint32_t index, uint32_t kind, uint32_t flags,
                      uint64_t offset, uint64_t target) {
    write(index * 32, kind);
    write(index * 32 + 4, flags);
    write(index * 32 + 8, offset);
    write(index * 32 + 16, target);
    write(index * 32 + 24, uint64_t{1});
  };
  constexpr uint32_t wandFlag = 3u << 1;
  constexpr uint32_t worFlag = 4u << 3;
  // Large trireg: bit 1 (0x2) + bit 6 (0x40) + bits 7..8 (3 << 7 = 0x180).
  constexpr uint32_t triregLargeFlag = 2u | 64u | 384u;
  // Driver strength encoding: (strength + 1) << 3 for s0, << 7 for s1; weak=3
  // -> 4.
  constexpr uint32_t weakFlags = (4u << 3) | (4u << 7);
  describe(0, kNetStateDescriptor, 1u | wandFlag, 0, UINT64_MAX);
  describe(1, kNetStateDescriptor, 1u | worFlag, 1, UINT64_MAX);
  describe(2, kNetStateDescriptor, 1u | triregLargeFlag, 2, UINT64_MAX);
  describe(3, kNetStateDescriptor, 1u, 3, UINT64_MAX);
  describe(4, kNetStateDescriptor, 1u, 4, UINT64_MAX);

  describe(5, kDriverStateDescriptor, 1u | wandFlag, drvW1, 0);
  describe(6, kDriverStateDescriptor, 1u | wandFlag, drvWa, 0);
  describe(7, kDriverStateDescriptor, 1u | 2u | 8192u, drvS, 2);
  describe(8, kDriverStateDescriptor, 1u | weakFlags, drvY2Weak, 3);
  describe(9, kDriverStateDescriptor, 1u | weakFlags, drvR2Weak, 4);

  uint64_t connectivity = descCount * 32;
  for (size_t i = 0; i != edges.size(); ++i) {
    uint64_t rec = connectivity + i * 32;
    write(rec, uint64_t{edges[i].from});
    write(rec + 8, uint64_t{edges[i].to});
    write(rec + 16, uint64_t{1});
    bytes[rec + 24] = edges[i].rFrom;
    bytes[rec + 25] = edges[i].rTo;
    bytes[rec + 26] = edges[i].kind;
    write(rec + 28, edges[i].id);
  }
  Image image{};
  image.data = bytes.data();
  image.size = bytes.size();
  image.stateDescriptorCount = descCount;
  image.connectivity = connectivity;
  image.connectivityCount = edges.size();
  image.stateBitCount = bitCount;
  ASSERT_TRUE(validateImage(image));

  talos_rt_execution_descriptor_v1 execution{};
  execution.version = TALOS_RT_VERSION;
  execution.state_bit_count = bitCount;
  talos_rt_context *created = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &created),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, CellNetwork::Destroy> context(created);
  for (uint32_t net = 0; net != nets; ++net)
    ASSERT_EQ(
        talos_rt_v1_native_state_register_static(created, net + 1, net, 1),
        TALOS_RT_OK);
  ASSERT_EQ(
      talos_rt_v1_native_state_register_static(created, nets + 1, drvWa, 1),
      TALOS_RT_OK);
  ASSERT_EQ(
      talos_rt_v1_native_state_register_static(created, nets + 2, drvS, 1),
      TALOS_RT_OK);
  created->designBytecodeImage = image;
  auto addPath = [&](uint64_t module, uint64_t site, uint64_t input,
                     uint64_t output, uint32_t control, uint64_t delay) {
    talos_rt_path_source_v1 source{output, control, 0, 0, 1};
    uint64_t zero = 0, one = 1;
    std::array<uint64_t, 12> delays;
    delays.fill(delay);
    ASSERT_EQ(talos_rt_v1_scheduler_procedural_path_register(
                  created, output, 1, site, 0, 1,
                  TALOS_RT_PATH_NET | TALOS_RT_PROCEDURAL_PATH_FULL, 0, 0,
                  nullptr, 0, 0, 1, &input, &zero, &one, &zero, delays.data(),
                  delays.data(), delays.data(), 1, &source, module),
              TALOS_RT_OK);
  };
  addPath(0, 1, talos_rt_v1_native_state_static_handle(nets + 1),
          talos_rt_v1_native_state_static_handle(2), 1, 4);
  addPath(1, 2, talos_rt_v1_native_state_static_handle(nets + 2),
          talos_rt_v1_native_state_static_handle(4), 2, 5);
  addPath(1, 3, talos_rt_v1_native_state_static_handle(nets + 2),
          talos_rt_v1_native_state_static_handle(5), 3, 5);

  auto setBit = [&](uint64_t pos, bool val, bool unk) {
    uint64_t mask = uint64_t{1} << pos;
    created->stateValue[0] = val ? (created->stateValue[0] | mask)
                                 : (created->stateValue[0] & ~mask);
    created->stateUnknown[0] = unk ? (created->stateUnknown[0] | mask)
                                   : (created->stateUnknown[0] & ~mask);
  };
  auto netChar = [&](uint32_t idx) {
    bool v = (created->stateValue[0] >> idx) & 1;
    bool u = (created->stateUnknown[0] >> idx) & 1;
    return u ? (v ? 'z' : 'x') : (v ? '1' : '0');
  };

  bool changed = false;
  created->schedulerTime = 0;
  setBit(drvW1, true, false);
  setBit(drvWa, false, false);
  setBit(drvS, true, false);
  setBit(drvY2Weak, false, false);
  setBit(drvR2Weak, false, false);
  // Every switch is on.
  NetAliasCache *cache = getNetAliasCache(image, created);
  ASSERT_TRUE(cache);
  for (const Edge &edge : edges)
    cache->controlledPassStates.at(edge.id) = 1;
  ASSERT_TRUE(resolveDrivenNets(image, created, drvW1, drvR2Weak + 1, changed));
  ASSERT_EQ(talos_rt_v1_scheduler_run(created), TALOS_RT_OK);
  EXPECT_EQ(netChar(0), '0');
  EXPECT_EQ(netChar(1), '0');
  EXPECT_EQ(netChar(2), '1');
  EXPECT_EQ(netChar(3), '1');
  EXPECT_EQ(netChar(4), '1');

  // Disconnect trireg s: La1 beats We0 on y2 (nmos), Me1 loses to We0 on r2
  // (rnmos).
  created->schedulerTime = 20;
  setBit(drvS, true, true);
  ASSERT_TRUE(resolveDrivenNets(image, created, drvS, drvS + 1, changed));
  ASSERT_EQ(talos_rt_v1_scheduler_run(created), TALOS_RT_OK);
  EXPECT_EQ(netChar(2), '1');
  EXPECT_EQ(netChar(3), '1');
  EXPECT_EQ(netChar(4), '0');
}

} // namespace

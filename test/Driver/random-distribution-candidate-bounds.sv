// REQUIRES: compiled-sampler
// RUN: talos --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// A distribution interval can use integral expressions for its endpoints
// (lrm-2023.txt:34794–34809).
module top;
  class CandidateBounds;
    rand bit [3:0] limit, value;
    bit [3:0] requested;
    constraint distribution {
      limit == requested;
      value dist {[0:limit] := 3, 15 := 5};
    }
  endclass

  class StateBound;
    bit [3:0] limit = 7;
    rand bit [3:0] value;
    constraint distribution { value dist {[0:limit] :/ 1}; value == limit; }
  endclass

  class CandidateRangeMass;
    rand bit [3:0] limit, value;
    constraint distribution {
      limit == 5;
      value dist {[0:limit] :/ 1, 15 := 1};
    }
  endclass

  class UnorderedCompanion;
    rand bit [3:0] limit, value;
    constraint distribution {
      limit inside {[3:5]};
      value dist {[0:limit] := 1};
    }
  endclass

  class ClippedBounds;
    rand bit [1:0] value;
    rand int start, end_point;
    int requested_start, requested_end;
    constraint distribution {
      start == requested_start;
      end_point == requested_end;
      value dist {[start:end_point] := 1, 0 := 1};
    }
  endclass

  class ConstantInverted;
    rand bit [2:0] value;
    constraint distribution { value dist {[5:2] := 1}; value == 3; }
  endclass

  class EmptyRangeWeight;
    rand bit [1:0] value;
    constraint distribution { value dist {[2:1] :/ 5, 0 := 1, 3 := 1}; }
  endclass

  class RuntimeEmptyRangeWeight;
    rand bit [1:0] value;
    rand int start, end_point;
    constraint distribution {
      start == 2;
      end_point == 1;
      value dist {[start:end_point] :/ 5, 0 := 1, 3 := 1};
    }
  endclass

  class InsideRange;
    rand bit [3:0] value;
    int lo = 5, hi = 2;
    constraint members { value inside {[lo:hi], [5:2], 0}; }
  endclass

  class SingletonWeights;
    rand bit [1:0] value;
    constraint distribution { value dist {0 := 1, 3 := 1}; }
  endclass

  CandidateBounds c = new;
  StateBound s = new;
  CandidateRangeMass range_mass = new;
  UnorderedCompanion unordered = new;
  ClippedBounds clipped = new;
  ConstantInverted constant_inverted = new;
  EmptyRangeWeight empty_weight = new;
  RuntimeEmptyRangeWeight runtime_empty_weight = new;
  InsideRange inside_range = new;
  SingletonWeights singletons = new;
  int limit_counts[3];
  int moving_edge_counts[3];
  initial begin
    int range_mass_hits, forward, reverse;
    automatic bit same_draws = 1;
    int runtime_zeros, runtime_threes;
    automatic bit inside_empty = 1;
    c.srandom(29);
    for (int limit = 3; limit <= 5; limit += 2) begin
      automatic bit saw_bound = 0;
      automatic int singleton_hits = 0;
      c.requested = limit;
      repeat (64) begin
        if (!c.randomize() || c.limit != limit ||
            (c.value > c.limit && c.value != 15))
          $fatal(1, "candidate interval yielded an illegal value");
        saw_bound |= c.value == c.limit;
        singleton_hits += c.value == 15;
      end
      $display("limit=%0d saw bound=%0b singleton hits=%0d",
               c.limit, saw_bound, singleton_hits);
    end
    if (!s.randomize()) $fatal;
    $display("state limit=%0d value=%0d", s.limit, s.value);
    range_mass.srandom(29);
    repeat (256) begin
      if (!range_mass.randomize() || range_mass.limit != 5 ||
          !(range_mass.value inside {[0:5], 15}))
        $fatal(1, "candidate range mass yielded an illegal value");
      range_mass_hits += range_mass.value == 15;
    end
    $display("equal range and singleton mass hits=%0d", range_mass_hits);
    unordered.srandom(29);
    repeat (256) begin
      if (!unordered.randomize() || !(unordered.limit inside {[3:5]}) ||
          unordered.value > unordered.limit)
        $fatal(1, "unordered distribution escaped its support");
      limit_counts[unordered.limit - 3]++;
      moving_edge_counts[unordered.limit - 3] += unordered.value == unordered.limit;
    end
    $display("limits=%0d,%0d,%0d edge hits=%0d,%0d,%0d",
             limit_counts[0], limit_counts[1], limit_counts[2],
             moving_edge_counts[0], moving_edge_counts[1], moving_edge_counts[2]);

    clipped.requested_start = 1;
    clipped.requested_end = 2;
    clipped.srandom(29);
    repeat (32) begin
      if (!clipped.randomize() || clipped.value > 2) $fatal;
      forward += clipped.value == 2;
    end
    clipped.requested_start = 2;
    clipped.requested_end = 1;
    clipped.srandom(29);
    repeat (32) begin
      if (!clipped.randomize() || clipped.value > 2) $fatal;
      reverse += clipped.value == 2;
    end
    clipped.requested_start = 4;
    clipped.requested_end = 5;
    if (!clipped.randomize()) $fatal;
    $display("forward=%0d reverse=%0d empty=%0d constant inverted solve=%0d",
             forward, reverse, clipped.value, constant_inverted.randomize());

    empty_weight.srandom(29);
    runtime_empty_weight.srandom(29);
    singletons.srandom(29);
    repeat (32) begin
      if (!empty_weight.randomize() || !runtime_empty_weight.randomize() ||
          !singletons.randomize() || !inside_range.randomize())
        $fatal;
      same_draws &= empty_weight.value == singletons.value;
      if (!(runtime_empty_weight.value inside {0, 3})) $fatal;
      runtime_zeros += runtime_empty_weight.value == 0;
      runtime_threes += runtime_empty_weight.value == 3;
      inside_empty &= inside_range.value == 0;
    end
    $display("empty range leaves constant singleton draws=%0b", same_draws);
    $display("runtime empty range singleton counts=%0d,%0d",
             runtime_zeros, runtime_threes);
    $display("inverted inside constant=%0b runtime=%0b constraint empty=%0b",
             3 inside {[5:2]}, 3 inside {[inside_range.lo:inside_range.hi]},
             inside_empty);
    $finish;
  end
endmodule

// CHECK: limit=3 saw bound=1 singleton hits=25
// CHECK-NEXT: limit=5 saw bound=1 singleton hits=19
// CHECK-NEXT: state limit=7 value=7
// CHECK-NEXT: equal range and singleton mass hits=130

// CHECK-NEXT: limits=64,93,99 edge hits=8,17,19
// CHECK-NEXT: forward=10 reverse=0 empty=0 constant inverted solve=0
// CHECK-NEXT: empty range leaves constant singleton draws=1
// CHECK-NEXT: runtime empty range singleton counts=19,13
// CHECK-NEXT: inverted inside constant=0 runtime=0 constraint empty=1

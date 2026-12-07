// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t --seed=43 | FileCheck %s

// Disabled and discarded soft size constraints leave the existing size
// unchanged (IEEE 1800-2023 18.4 and 18.5.13.2,
// lrm-2023.txt:34421–34426,35919–35933).
module top;
  class C;
    rand bit [3:0] data[];
    constraint defaults { soft data.size() == 2; }
  endclass
  class T;
    rand bit [3:0] data[];
    constraint impossible { soft data.size() == -1; }
  endclass
  class Guarded;
    rand bit [3:0] data[];
    rand bit token;
    constraint select_size {
      if (data.size() != 2) token == 1;
      token == 0;
      soft data.size() == -1;
    }
  endclass
  class PrioritySizes;
    rand bit data[];
    constraint defaults { soft data.size() == 2; soft data.size() == 3; }
  endclass
  class DiscardLatest;
    rand bit data[];
    constraint defaults { soft data.size() == 2; soft data.size() == -1; }
  endclass
  class ElementSizes;
    rand bit [3:0] data[];
    bit fail_last;
    bit fail_second;
    constraint sizing { soft data.size() inside {[1:3]}; }
    constraint elements {
      foreach (data[i]) {
        data[i] == i + 4;
        if (fail_last && i == 4) data[i] == 0;
        if (fail_second && i == 1) data[i] == 0;
      }
    }
  endclass
  C c = new;
  T t = new;
  Guarded guarded = new;
  PrioritySizes priority_sizes = new;
  DiscardLatest discard_latest = new;
  ElementSizes elements = new;
  bit result;
  initial begin
    c.data = '{7};
    result = c.randomize() with { disable soft data.size(); };
    $display("disabled=%0b size=%0d first=%0d", result, c.data.size(),
             c.data[0]);
    result = c.randomize();
    $display("enabled=%0b size=%0d data=%0d,%0d", result, c.data.size(),
             c.data[0], c.data[1]);
    result = c.randomize() with { disable soft data.size(); data.size() == 4; };
    $display("hard=%0b size=%0d", result, c.data.size());
    t.data = '{8, 9, 10};
    result = t.randomize();
    $display("discarded=%0b size=%0d data=%0d,%0d,%0d", result, t.data.size(),
             t.data[0], t.data[1], t.data[2]);
    guarded.data = '{6, 7, 8};
    result = guarded.randomize();
    $display("hard-guard=%0b size=%0d token=%0d", result,
             guarded.data.size(), guarded.token);
    result = priority_sizes.randomize();
    $display("later-wins=%0b size=%0d", result, priority_sizes.data.size());
    result = discard_latest.randomize();
    $display("earlier-kept=%0b size=%0d", result, discard_latest.data.size());

    elements.srandom(17);
    elements.data = '{9, 9, 9, 9, 9};
    result = elements.randomize();
    $display("soft-rows=%0b size=%0d first=%0d last=%0d", result,
             elements.data.size(), elements.data[0],
             elements.data[elements.data.size()-1]);
    elements.data = '{9, 9, 9, 9, 9};
    result = elements.randomize() with { disable soft data.size(); };
    $display("kept-rows=%0b size=%0d values=%0d,%0d,%0d,%0d,%0d", result,
             elements.data.size(), elements.data[0], elements.data[1],
             elements.data[2], elements.data[3], elements.data[4]);
    elements.data = '{9, 9, 9, 9, 9};
    elements.fail_last = 1;
    result = elements.randomize() with { disable soft data.size(); };
    $display("failed-rows=%0b size=%0d values=%0d,%0d,%0d,%0d,%0d", result,
             elements.data.size(), elements.data[0], elements.data[1],
             elements.data[2], elements.data[3], elements.data[4]);

    // The size preference is solved before the foreach. Its chosen size of
    // two exposes an impossible row, so the call fails and retains size one
    // (18.5.7.1, lrm-2023.txt:35213–35220).
    elements.data = '{9};
    elements.fail_last = 0;
    elements.fail_second = 1;
    result = elements.randomize() with { soft data.size() == 2; };
    $display("soft-failed-row=%0b size=%0d first=%0d", result,
             elements.data.size(), elements.data[0]);
    $finish;
  end
endmodule

// CHECK: disabled=1 size=1 first=9
// CHECK-NEXT: enabled=1 size=2 data=5,0
// CHECK-NEXT: hard=1 size=4
// CHECK-NEXT: discarded=1 size=3 data=11,14,15
// CHECK-NEXT: hard-guard=1 size=2 token=0
// CHECK-NEXT: later-wins=1 size=3
// CHECK-NEXT: earlier-kept=1 size=2
// CHECK-NEXT: soft-rows=1 size=2 first=4 last=5
// CHECK-NEXT: kept-rows=1 size=5 values=4,5,6,7,8
// CHECK-NEXT: failed-rows=0 size=5 values=9,9,9,9,9
// CHECK-NEXT: soft-failed-row=0 size=1 first=9

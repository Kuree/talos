// RUN: talos --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// Only preferences referring to the selected element are disabled
// (lrm-2023.txt:34399–34400,35930–35933,35952,76878–76885).
module top;
  class C;
    rand bit [3:0] value[2];
    int index;
    constraint defaults {
      foreach (value[i]) soft value[i] == 11;
    }
  endclass

  class Pair;
    rand bit [3:0] value[3];
    int index;
    constraint defaults {
      soft value[0] < value[1];
      soft value[2] == 11;
    }
  endclass

  class StateReference;
    rand bit [3:0] value[2];
    int index;
    constraint defaults { soft value[index] == 11; }
  endclass

  class StateArray;
    rand bit [3:0] value;
    bit [3:0] cfg[2] = '{3, 11};
    int index = 1;
    constraint defaults { soft value == cfg[index]; }
  endclass

  class DynamicArray;
    rand bit [3:0] value[];
    int index = 1;
    constraint defaults {
      value.size() == 2;
      foreach (value[i]) soft value[i] == 11;
    }
  endclass

  C c = new;
  Pair pair = new;
  StateReference state_ref = new;
  StateArray state_array = new;
  DynamicArray dynamic_array = new;
  bit alternatives[2];
  bit pair_alternatives[2];
  initial begin
    c.srandom(13);
    if (!c.randomize() || c.value[0] != 11 || c.value[1] != 11)
      $fatal(1, "defaults are not active");
    $display("defaults=%0d,%0d", c.value[0], c.value[1]);
    for (int selected = 0; selected < 2; selected++) begin
      c.index = selected;
      repeat (16) begin
        if (!c.randomize() with {
          disable soft value[index];
          value[0] inside {4, 11};
          value[1] inside {4, 11};
        })
          $fatal(1, "disable soft solve failed");
        if (c.value[1 - selected] != 11)
          $fatal(1, "the other element lost its default");
        alternatives[selected] |= c.value[selected] == 4;
      end
    end
    $display("selected can differ=%0b,%0b", alternatives[0], alternatives[1]);

    c.index = 2;
    if (!c.randomize() with { disable soft value[index]; })
      $fatal(1, "out-of-range disable failed");
    $display("out of range=%0d,%0d", c.value[0], c.value[1]);

    pair.srandom(13);
    for (int selected = 0; selected < 2; selected++) begin
      pair.index = selected;
      repeat (16) begin
        if (!pair.randomize() with {
          disable soft value[index];
          value[0] inside {4, 11};
          value[1] inside {4, 11};
        } || pair.value[2] != 11)
          $fatal(1, "multi-element preference solve failed");
        pair_alternatives[selected] |= pair.value[0] >= pair.value[1];
      end
    end
    $display("pair can differ=%0b,%0b", pair_alternatives[0],
             pair_alternatives[1]);

    state_ref.srandom(13);
    for (int selected = 0; selected < 2; selected++) begin
      automatic bit saw_alternative = 0;
      state_ref.index = selected;
      repeat (16) begin
        if (!state_ref.randomize() with {
          disable soft value[0];
          value[0] inside {4, 11};
          value[1] inside {4, 11};
        })
          $fatal(1, "state-selected preference solve failed");
        saw_alternative |= state_ref.value[selected] == 4;
      end
      $display("state reference index=%0d can differ=%0b",
               selected, saw_alternative);
    end

    state_array.srandom(13);
    alternatives[0] = 0;
    repeat (16) begin
      if (!state_array.randomize() with {
        disable soft value;
        value inside {4, 11};
      })
        $fatal(1, "state array preference solve failed");
      alternatives[0] |= state_array.value == 4;
    end
    $display("state array can differ=%0b", alternatives[0]);

    dynamic_array.srandom(13);
    alternatives[1] = 0;
    repeat (16) begin
      if (!dynamic_array.randomize() with {
        disable soft value[index];
        value[1] inside {4, 11};
      } || dynamic_array.value[0] != 11)
        $fatal(1, "dynamic array preference solve failed");
      alternatives[1] |= dynamic_array.value[1] == 4;
    end
    $display("dynamic array can differ=%0b", alternatives[1]);
    $finish;
  end
endmodule

// CHECK: defaults=11,11
// CHECK-NEXT: selected can differ=1,1
// CHECK-NEXT: out of range=11,11
// CHECK-NEXT: pair can differ=1,1
// CHECK-NEXT: state reference index=0 can differ=1
// CHECK-NEXT: state reference index=1 can differ=0
// CHECK-NEXT: state array can differ=1
// CHECK-NEXT: dynamic array can differ=1

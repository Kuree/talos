// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 18.4, 18.5.8: handles name random objects that lie at regular
// and irregular places of the call, an object that rand_mode() disables, an
// object outside of the call, or none. Each object has variables of several
// types.
class Item;
  rand bit [6:0] a;
  rand bit signed [10:0] b;
  rand logic [3:0] c;
  rand bit d;
  Item other;
  constraint k {
    a == other.a + 7'd1;
    b < other.b;
    c != other.c;
    d == !other.d;
    other.a[2:0] != 3'd1;
  }
endclass
class Group;
  rand Item single;
  rand bit [4:0] padding;
  rand Item items[5];
  Item outside;
  function new();
    single = new;
    outside = new;
    foreach (items[i]) items[i] = new;
  endfunction
endclass
module top;
  Group group;
  Item disabled;
  int bad;
  function void check(Item item);
    if (item.a != 7'(item.other.a + 1) || !(item.b < item.other.b) ||
        item.c === item.other.c || item.d == item.other.d ||
        item.other.a[2:0] == 1)
      bad++;
  endfunction
  initial begin
    group = new;
    group.outside.a = 3;
    group.outside.b = 1000;
    group.outside.c = 2;
    group.outside.d = 1;
    disabled = group.items[2];
    for (int round = 0; round < 8; round++) begin
      group.single.other = round[0] ? group.outside : group.items[4];
      group.items[0].other = group.single;
      group.items[1].other = group.items[0];
      group.items[2].other = group.outside;
      group.items[3].other = round[1] ? group.items[2] : group.single;
      group.items[4].other = group.outside;
      if (round == 4) begin
        disabled.a = 4;
        disabled.b = -3;
        disabled.c = 7;
        disabled.d = 0;
        disabled.rand_mode(0);
      end
      if (!group.randomize()) bad++;
      check(group.single);
      foreach (group.items[i]) check(group.items[i]);
      if (round >= 4 && (disabled.a != 4 || disabled.b != -3)) bad++;
    end
    group.items[1].other = null;
    // CHECK: null 0
    // CHECK-NEXT: bad 0
    $display("null %0d", group.randomize());
    $display("bad %0d", bad);
  end
endmodule

// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 18.5.8: a handle outside of a random container that names none
// of its elements reads a state variable.
class Base;
  rand bit [7:0] len;
endclass
class Packet extends Base;
endclass
class Other extends Base;
endclass
class Queue;
  rand Packet packets[$];
  Packet previous;
  Base base;
  Other other;
  rand bit [7:0] limit;
  constraint above {
    limit > previous.len;
    limit != base.len;
    limit != other.len;
  }
  function new();
    Packet packet;
    previous = new;
    base = previous;
    other = new;
    repeat (3) begin
      packet = new;
      packets.push_back(packet);
    end
  endfunction
endclass
// A read in a part that the state rules out has no effect (18.5.12), and a
// variable whose rand_mode() is off is a state variable (18.8).
class Guarded;
  rand Packet packets[];
  Packet last;
  bit read;
  rand bit [7:0] limit;
  constraint reads {
    if (read && last.len == 5) limit == 1;
    (!read || last.len == 5) -> limit < 90;
    !read || limit == last.len;
    read ? limit == last.len : 1;
    read -> limit == last.len;
    limit != (read ? last.len : 8'd3);
  }
  function new();
    packets = new[3];
    foreach (packets[i]) packets[i] = new;
    last = packets[2];
  endfunction
endclass
class Last;
  rand Packet packets[];
  Packet last;
  rand bit [7:0] limit;
  constraint reads { limit == last.len; }
  function new();
    packets = new[3];
    foreach (packets[i]) packets[i] = new;
    last = packets[2];
  endfunction
endclass
class Table;
  rand Packet packets[string];
  Packet handles[2];
  rand bit [7:0] total;
endclass
module top;
  Queue queue;
  Table lookup;
  Packet reference;
  Guarded guarded;
  Last last;
  int bad;
  initial begin
    queue = new;
    queue.previous.len = 200;
    queue.other.len = 255;
    repeat (20)
      if (!queue.randomize() || queue.limit <= 200 || queue.limit == 255)
        bad++;
    lookup = new;
    reference = new;
    reference.len = 100;
    lookup.packets["a"] = new;
    lookup.packets["b"] = null;
    foreach (lookup.handles[i]) begin
      lookup.handles[i] = new;
      lookup.handles[i].len = 60 + i;
    end
    repeat (20) begin
      if (!(lookup.randomize() with { total > reference.len; }) ||
          lookup.total <= 100)
        bad++;
      if (!(lookup.randomize() with { total < local::reference.len; }) ||
          lookup.total >= 100)
        bad++;
      if (!(lookup.randomize() with { foreach (handles[i]) total < handles[i].len; }) ||
          lookup.total >= 60)
        bad++;
    end
    guarded = new;
    repeat (20)
      if (!guarded.randomize() || guarded.limit >= 90 || guarded.limit == 3)
        bad++;
    last = new;
    last.packets.rand_mode(0);
    last.last.len = 77;
    if (!last.randomize() || last.limit != 77 || last.last.len != 77)
      bad++;
    last.packets.rand_mode(1);
    last.last.len.rand_mode(0);
    if (!last.randomize() || last.limit != 77 || last.last.len != 77)
      bad++;
    // CHECK: bad 0
    $display("bad %0d", bad);
  end
endmodule

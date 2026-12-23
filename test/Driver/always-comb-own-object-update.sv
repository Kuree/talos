// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1: always_comb runs again when an object changes that
// it read through a handle it then replaces, also where the process updates
// another object with a nonblocking assignment. Its own update does not run it
// again.
class Node;
  int f, g;
endclass

module top;
  Node source, other, sink, held, counted, watched, queue[$];
  int y, z, w, total;
  int runs;

  function automatic void update(Node node, int value);
    node.g <= value;
  endfunction

  always_comb begin
    held = source;
    y = 0;
    if (held != null)
      y = held.f;
    held = null;
    if (sink != null)
      sink.g <= y;
  end

  // The update reaches the property that the process read, in a function.
  always_comb begin
    counted = other;
    z = 0;
    if (counted != null) begin
      z = counted.g;
      if (counted.g < 100)
        update(counted, counted.g + 1);
    end
    counted = null;
    runs++;
  end

  // It runs for the update of another process.
  always_comb begin
    watched = sink;
    w = 0;
    if (watched != null)
      w = watched.g;
    watched = null;
  end

  // The loop variable selects the object.
  always_comb begin
    total = 0;
    foreach (queue[i])
      total += queue[i].f;
    if (sink != null)
      sink.f <= total;
  end

  initial begin
    automatic Node first = new, second = new;
    int earlier;
    sink = new;
    queue.push_back(first);
    queue.push_back(second);
    #1 source = first;
    #1 first.f = 7;
    #1 $display("y %0d g %0d w %0d total %0d f %0d", y, sink.g, w, total,
                sink.f);
    // CHECK: y 7 g 7 w 7 total 7 f 7
    first.f = 8;
    second.f = 20;
    #1 $display("y %0d g %0d w %0d total %0d f %0d", y, sink.g, w, total,
                sink.f);
    // CHECK-NEXT: y 8 g 8 w 8 total 28 f 28
    other = second;
    #1 earlier = runs;
    second.g = 40;
    #1 $display("z %0d g %0d runs %0d", z, second.g, runs - earlier);
    // CHECK-NEXT: z 40 g 41 runs 1
    $finish(0);
  end
endmodule

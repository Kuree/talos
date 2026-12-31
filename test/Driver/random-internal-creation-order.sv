// RUN: talos -O3 %s -o %t && %t > %t.first && %t +peek > %t.peek && %t +reverse > %t.reverse
// RUN: cmp %t.first %t.peek && cmp %t.first %t.reverse && FileCheck %s < %t.first
// RUN: talos -O0 %s -o %t.o0 && %t.o0 +reverse > %t.other && cmp %t.first %t.other
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc +peek > %t.other && cmp %t.first %t.other

// IEEE 1800-2023 9.7, 18.13.4, 18.14.2. Neither reading a waiting
// process's state nor drawing in the opposite order changes the streams.
// Two more actions finish without drawing or reading their states.
module top;
  process a, b, c, d;
  int unsigned x, y;
  bit reverse;
  task automatic first();
    a = process::self();
    if (reverse) #3; else #2;
    x = $urandom;
  endtask
  task automatic second();
    b = process::self();
    if (reverse) #2; else #3;
    y = $urandom;
  endtask
  function automatic void save_c(); c = process::self(); endfunction
  function automatic void save_d(); d = process::self(); endfunction

  initial begin
    string state, peek;
    process p;
    p = process::self();
    p.srandom(12345);
    state = p.get_randstate();
    reverse = $test$plusargs("reverse");
    assert #0 (0) else first();
    assert #0 (0) else second();
    assert #0 (0) else save_c();
    assert #0 (0) else save_d();
    #1;
    if ($test$plusargs("peek")) peek = b.get_randstate();
    // CHECK: waiting 1 finished 1 distinct 1
    $display("waiting %b finished %b distinct %b",
             a.status() == process::WAITING && b.status() == process::WAITING,
             c.status() == process::FINISHED && d.status() == process::FINISHED,
             c.get_randstate() != d.get_randstate());
    #3;
    // CHECK: draws {{[0-9a-f]+ [0-9a-f]+}} distinct 1 parent 1
    $display("draws %h %h distinct %b parent %b", x, y, x != y,
             state == p.get_randstate());
  end
endmodule

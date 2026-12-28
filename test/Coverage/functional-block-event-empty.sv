// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// IEEE 1800-2023 19.3: a block event samples at the start and at the end of the
// execution of a block, task or function, also of one without a statement.

module top;
  int value, count;

  function int next();
    return ++count;
  endfunction
  function void empty();
  endfunction
  // Its variables are initialized before it begins.
  task automatic declares();
    int local_value = next();
  endtask
  task blocks();
    value = 3;
    begin : sequential
    end
    value = 4;
    fork : parallel
    join
  endtask

  covergroup begins @@(begin empty or begin declares or
                       begin top.blocks.sequential or
                       begin top.blocks.parallel);
    coverpoint value { bins values[] = {[1:8]}; }
    coverpoint count { bins one = {1}; }
  endgroup
  covergroup ends @@(end empty or end declares or end top.blocks.sequential or
                     end top.blocks.parallel);
    coverpoint value { bins values[] = {[1:4]}; }
  endgroup
  begins at_begin;
  ends at_end;

  initial begin
    value = 0;
    count = 0;
    at_begin = new;
    at_end = new;
    value = 1;
    empty();
    $display("%0.1f %0.1f", at_begin.get_coverage(), at_end.get_coverage());
    value = 2;
    declares();
    blocks();
    $display("%0.1f %0.1f", at_begin.get_coverage(), at_end.get_coverage());
  end
endmodule

// CHECK: {{^}}6.2 25.0
// CHECK-NEXT: {{^}}75.0 100.0

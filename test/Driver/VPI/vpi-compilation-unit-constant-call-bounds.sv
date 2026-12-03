// RUN: talos --std=1800-2023 --top=top --vpi=read -O0 -emit-sim --mlir-print-debuginfo %s %S/Inputs/constant-call-other-unit.sv -o %t.read.mlir
// RUN: env TALOS_TEST_INPUT=%t.read.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.CompilationUnitConstantCallBounds
// RUN: talos --std=1800-2023 --top=top --vpi=read -emit-slang --mlir-print-debuginfo %s %S/Inputs/constant-call-other-unit.sv | talos-opt --convert-slang-to-talos '--lower-talos-to-sim=vpi=read opt-level=0' --mlir-print-debuginfo -o %t.imported.mlir
// RUN: env TALOS_TEST_INPUT=%t.imported.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.CompilationUnitConstantCallBounds
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 --execution-tier=bytecode -DEXECUTE %s %S/Inputs/constant-call-other-unit.sv -o %t.bytecode && %t.bytecode
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 --execution-tier=native -DEXECUTE %s %S/Inputs/constant-call-other-unit.sv -o %t.native && %t.native

package timing_functions;
  localparam int OFFSET = 2;
  function automatic int add(input int lhs, input int rhs = OFFSET);
    return lhs + rhs;
  endfunction
  sequence package_call;
    1 ##(add(1)) 1;
  endsequence
endpackage

sequence forward_call;
  1 ##(later(2)) 1;
endsequence

function automatic int later(input int n);
  return n + 1;
endfunction

localparam int OFFSET = 7;
typedef enum int { TWO = 2 } cycle_count;
function automatic logic [95:0] wide();
  return 3;
endfunction
function automatic int count(input int n);
  return n + 1;
endfunction

sequence named_call(int n, bit a, bit b);
  a ##(timing_functions::add(.rhs(2), .lhs(n))) b;
endsequence

sequence defaulted_call(int n, bit a, bit b);
  a ##(timing_functions::add(n)) b;
endsequence

sequence closed_call(bit a, bit b);
  a ##(count(1 + 1)) b;
endsequence

sequence no_formals;
  1 ##(count(2)) 1;
endsequence

sequence ranged_call(int n, bit a, bit b);
  a ##[n:count(2)] b;
endsequence

sequence equal_calls(int n, bit a, bit b);
  a ##[count(n):count(.n(n))] b;
endsequence

sequence wide_call;
  1 ##(wide()) 1;
endsequence

sequence enum_call;
  1 ##(count(TWO)) 1;
endsequence

logic [3:0] query_value;
sequence builtin_closed;
  1 ##($clog2(9)) 1;
endsequence

sequence builtin_dependent(int n, bit a, bit b);
  a ##($clog2(n)) b;
endsequence

sequence builtin_same(int n, bit a, bit b);
  a ##[$clog2(n):$clog2((n))] b;
endsequence

sequence builtin_bits_formal(shortint n);
  1 ##($bits(n)) 1;
endsequence

sequence builtin_bits_variable;
  1 ##($bits(query_value)) 1;
endsequence

sequence builtin_bits_select;
  1 ##($bits(query_value[1:0])) 1;
endsequence

property next_call(int n, bit condition);
  nexttime[count(n)] condition;
endproperty

module top;
  logic [3:0] query_copy;
  assign query_copy = query_value;
  sequence module_call;
    1 ##(timing_functions::add(1)) 1;
  endsequence
`ifdef EXECUTE
  bit clk, a = 1, b;
  int named_hits, default_hits, closed_hits, equal_hits, builtin_hits;
  always #1 clk = !clk;
  cover sequence (@(posedge clk) named_call(1, a, b)) named_hits++;
  cover sequence (@(posedge clk) defaulted_call(1, a, b)) default_hits++;
  cover sequence (@(posedge clk) closed_call(a, b)) closed_hits++;
  cover sequence (@(posedge clk) equal_calls(2, a, b)) equal_hits++;
  cover sequence (@(posedge clk) builtin_dependent(5, a, b)) builtin_hits++;
  initial begin
    #2 a = 0;
    #4 b = 1;
    #2 b = 0;
    #4;
    if (named_hits != 1 || default_hits != 1 || closed_hits != 1 ||
        equal_hits != 1 || builtin_hits != 1)
      $fatal(1, "incorrect constant call after elaboration");
    $finish;
  end
`endif
endmodule

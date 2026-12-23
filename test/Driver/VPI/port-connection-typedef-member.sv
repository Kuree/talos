// RUN: talos --vpi=full -emit-sim %s | FileCheck %s

// A port connected to a structure member whose type is a typedef: the high
// connection has the type of the declared member, with its typedef (IEEE
// 1800-2023 37.14, 37.26).
// CHECK: simulation.vpi_expression.decl{{.*}}typedefAliases = [@{{[^]]+}}]{{.*}}simulation.vpi_expression_member_index = 1
// CHECK: simulation.vpi_expression.decl{{.*}}typedefAliases = [@{{[^]]+}}]{{.*}}simulation.vpi_expression_member_index = 1
package types;
  typedef logic [15:0] line_t;
  typedef struct packed { logic valid; line_t data; } result_t;
endpackage
module leaf(input types::line_t d);
endmodule
interface bus;
  types::result_t r;
  modport in(input r);
endinterface
module viaModport(bus.in b);
  leaf l(.d(b.r.data));
endmodule
module top;
  bus b();
  viaModport m(b);
  leaf direct(.d(b.r.data));
endmodule

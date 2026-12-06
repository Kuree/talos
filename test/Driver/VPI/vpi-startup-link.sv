// REQUIRES: native-elf
// Each library's startup table runs once, in positional-input order, before
// the lifecycle callbacks; the simulator exports the vpi_* routines that an
// immediately bound library needs.
// RUN: mkdir -p %t.dir/lib %t.dir/bin
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi_startup_first.c -I%resource_dir/include -Wl,-soname,libtalos_vpi_first.so -o %t.dir/lib/libtalos_vpi_first.so
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi_startup_second.c -I%resource_dir/include -Wl,-soname,libtalos_vpi_second.so -Wl,-z,now -o %t.dir/lib/libtalos_vpi_second.so
// RUN: cd %t.dir && talos --vpi=full %s lib/libtalos_vpi_first.so lib/libtalos_vpi_first.so lib/libtalos_vpi_second.so -o bin/simulator
// RUN: %t.dir/bin/simulator | FileCheck %s --check-prefix=OUTPUT
// RUN: llvm-readelf -d %t.dir/bin/simulator | FileCheck %s --check-prefix=DYNAMIC
// RUN: llvm-readelf --dyn-syms %t.dir/bin/simulator | FileCheck %s --check-prefix=EXPORTS

module vpi_top;
  bit value;
  initial begin
    if (!value) $fatal(1, "startup VPI write was not visible");
    $display("run");
  end
  final $display("final marker");
endmodule

// OUTPUT: startup first value=1
// OUTPUT-NEXT: startup second
// OUTPUT-NEXT: start simulation
// OUTPUT-NEXT: run
// OUTPUT-NEXT: final marker
// OUTPUT-NEXT: end simulation
// DYNAMIC: (RUNPATH)      Library runpath: [$ORIGIN/../lib]
// DYNAMIC: (NEEDED)       Shared library: [libtalos_vpi_first.so]
// DYNAMIC-NOT: libtalos_vpi_first.so
// DYNAMIC: (NEEDED)       Shared library: [libtalos_vpi_second.so]
// EXPORTS-DAG: vpi_handle_by_name
// EXPORTS-DAG: vpi_get_value
// EXPORTS-DAG: vpi_put_value
// EXPORTS-DAG: vpi_register_cb
// EXPORTS-DAG: vpi_printf

// RUN: %split-file %s %t
// RUN: cd %t && not talos -DSTART design.sv -o sim 2>&1 | FileCheck %s --check-prefix=INSTANCE
// RUN: cd %t && talos design.sv -o sim
// RUN: cd %t && not ./sim +file=instance.sdf 2>&1 | FileCheck %s --check-prefix=INSTANCE
// RUN: cd %t && not ./sim +file=section.sdf 2>&1 | FileCheck %s --check-prefix=SECTION
// RUN: cd %t && ./sim +file=environment.sdf 2>&1 | FileCheck %s --check-prefix=ENV

// INSTANCE: instance.sdf:2:26: {{.*}}INSTANCE needs one path, '*' or no argument
// INSTANCE-NOT: done
// SECTION: section.sdf:4:5: {{.*}}unknown SDF CELL section 'DELAAY'
// SECTION-NOT: done
// ENV-NOT: warning
// ENV: done

//--- design.sv
module top;
  string file;
  initial begin
`ifdef START
    $sdf_annotate("instance.sdf");
`else
    if ($value$plusargs("file=%s", file)) #1 $sdf_annotate(file);
`endif
    $display("done");
  end
endmodule

//--- instance.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "top") (INSTANCE foo bar)))

//--- section.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "top") (INSTANCE)
    (DELAY (ABSOLUTE (IOPATH a y (3))))
    (DELAAY (ABSOLUTE (IOPATH a y (4))))))

//--- environment.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "other") (INSTANCE u)
    (TIMINGENV (PATHCONSTRAINT a y (3)))))

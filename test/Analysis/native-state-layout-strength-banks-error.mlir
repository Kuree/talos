// RUN: not talos-opt %s --test-talos-native-state-layout-analysis 2>&1 | FileCheck %s

module {
  simulation.design @interleaved_strength_banks {
    simulation.scope.decl 0
    simulation.net.decl 0 in 0 : !simulation.logic<1> design
    simulation.driver.decl 0 in 0 drives 0 :
        !simulation.logic<1> design <{
          strength0 = 6 : i32,
          strength1 = 0 : i32
        }> {
          simulation.strength_group = 9 : i64,
          simulation.strength_bank = 0 : i32
        }
    simulation.driver.decl 1 in 0 drives 0 :
        !simulation.logic<1> design
    simulation.driver.decl 2 in 0 drives 0 :
        !simulation.logic<1> design <{
          strength0 = 0 : i32,
          strength1 = 6 : i32
        }> {
          simulation.strength_group = 9 : i64,
          simulation.strength_bank = 1 : i32
        }
  }
}

// CHECK: complementary driver strength banks must be adjacent low/high

//------------------------------- -*- C++ -*- -------------------------------//
// Copyright Celeritas contributors: see top-level COPYRIGHT file for details
// SPDX-License-Identifier: (Apache-2.0 OR MIT)
//---------------------------------------------------------------------------//
//! \file RunAction.hh
//! \brief Definition of the RunAction class
//---------------------------------------------------------------------------//
#pragma once

#include <chrono>
#include <memory>
// Geant4
#include "G4GenericMessenger.hh"
#include "G4String.hh"
#include "G4UserRunAction.hh"

#include "corecel/Types.hh"

// Local
#include "DetectorConstruction.hh"
#include "OpticalOffloadMode.hh"

namespace legend
{
  //---------------------------------------------------------------------------//
  /*!
   * Initialize Celeritas and analysis output for each Geant4 run.
   */
  class RunAction final : public G4UserRunAction
  {
  public:
    RunAction(SensitiveDetectorType detector_type,
              OpticalOffloadMode offload_mode,
              celeritas::size_type num_track_slots);

    //! Initialize Celeritas and open analysis output for a run.
    void BeginOfRunAction(G4Run const *run) final;

    //! Write analysis output and finalize Celeritas for a run.
    void EndOfRunAction(G4Run const *run) final;

  private:
    //! Print the effective source and transport configuration.
    void print_run_configuration(G4Run const &run) const;

    SensitiveDetectorType detector_type_;
    OpticalOffloadMode offload_mode_;
    celeritas::size_type num_track_slots_;
    std::chrono::time_point<std::chrono::high_resolution_clock> start_time_;
    double run_time_{0};
    G4String file_name_{"out.csv"};
    std::unique_ptr<G4GenericMessenger> messenger_;
  };

  //---------------------------------------------------------------------------//
} // namespace legend

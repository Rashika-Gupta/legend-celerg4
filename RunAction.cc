//------------------------------- -*- C++ -*- -------------------------------//
// Copyright Celeritas contributors: see top-level COPYRIGHT file for details
// SPDX-License-Identifier: (Apache-2.0 OR MIT)
//---------------------------------------------------------------------------//
//! \file RunAction.cc
//! \brief Implementation of the RunAction class
//---------------------------------------------------------------------------//

#include "RunAction.hh"

#include "EventOutput.hh"

#include <string>

// Geant4
#include "G4AnalysisManager.hh"
#include "G4Run.hh"
#include "G4RunManager.hh"
#include "G4SystemOfUnits.hh"
#include "G4Threading.hh"
#include "G4ios.hh"

// Celeritas
#include "accel/TrackingManagerIntegration.hh"
#include "corecel/Assert.hh"
#include "corecel/sys/Environment.hh"

// Local
#include "CelerOpticalGunRunner.hh"
#include "PrimaryGeneratorAction.hh"

namespace legend
{
    //---------------------------------------------------------------------------//
    /*!
     * Construct the run action and its output-file command.
     */
    RunAction::RunAction(SensitiveDetectorType detector_type,
                         OpticalOffloadMode offload_mode,
                         celeritas::size_type num_track_slots)
        : detector_type_(detector_type), offload_mode_(offload_mode), num_track_slots_(num_track_slots), messenger_(std::make_unique<G4GenericMessenger>(
                                                                                                             this, "/legend/output/", "LEGEND analysis output"))
    {
        messenger_->DeclareProperty("file", file_name_, "File Name to Save");

        // Analysis objects must be booked before the output file is opened.
        // In MT mode this constructor runs once for the master and each worker.
        auto *analysis_manager = G4AnalysisManager::Instance();
        CELER_ASSERT(analysis_manager);
        analysis_manager->SetNtupleMerging(true);
        EventOutput::create_ntuples(*analysis_manager);
    }

    //---------------------------------------------------------------------------//
    /*!
     * Initialize the selected Celeritas integration and analysis output.
     */
    void RunAction::BeginOfRunAction(G4Run const *run)
    {
        CELER_EXPECT(run);

        std::string const transport = celeritas::getenv("CELER_DISABLE") == "1" ? "geant4" : "celeritas";
        if (transport == "celeritas")
        {
            if (offload_mode_ == OpticalOffloadMode::optical_gun)
            {
                std::cout << "Beginning of run action for optical gun";

                CelerOpticalGunRunner::Instance().BeginOfRunAction();
            }
            else
            {
                celeritas::TrackingManagerIntegration::Instance().BeginOfRunAction(run);
            }
        }

        auto *analysis_manager = G4AnalysisManager::Instance();
        CELER_ASSERT(analysis_manager);

        analysis_manager->SetFileName(file_name_);

        std::string const detector = to_cstring(detector_type_);
        std::string const output_file = transport + "-" + detector + "-" + file_name_;

        CELER_VALIDATE(analysis_manager->OpenFile(output_file),
                       << "failed to open analysis output '" << output_file << "'");

        G4cout << "Generating " << output_file << G4endl;
        if (G4Threading::IsMasterThread())
        {
            EventOutput::write_run_info(*analysis_manager, detector, transport);
        }

        start_time_ = std::chrono::high_resolution_clock::now();
        run_time_ = 0;
        G4cout << "### Run started ###" << G4endl;
    }

    //---------------------------------------------------------------------------//
    /*!
     * Write output and finalize Celeritas.
     */
    void RunAction::EndOfRunAction(G4Run const *run)
    {
        CELER_EXPECT(run);

        auto const duration = std::chrono::high_resolution_clock::now() - start_time_;
        run_time_ = std::chrono::duration_cast<std::chrono::duration<double>>(duration)
                        .count();

        if (!G4Threading::IsMultithreadedApplication() || G4Threading::IsMasterThread())
        {
            G4cout << "Run time: " << run_time_ << " seconds" << G4endl;
        }

        // The MT master generates no primaries, so only workers report
        if (auto const &gt = generation_times(); gt.photons > 0)
        {
            double const total = gt.seconds + gt.convert_seconds;
            G4cout << "Geant4 primary generation: " << gt.seconds
                   << " s, track conversion: " << gt.convert_seconds
                   << " s, total " << total << " s for " << gt.photons
                   << " photons (" << total / gt.photons << " s/photon)"
                   << G4endl;
        }

        auto *analysis_manager = G4AnalysisManager::Instance();
        CELER_ASSERT(analysis_manager);

        if (G4Threading::IsMasterThread())
        {
            G4cout << "Saving events to " << analysis_manager->GetFileName()
                   << G4endl;
        }
        analysis_manager->Write();
        analysis_manager->CloseFile();

        if (offload_mode_ == OpticalOffloadMode::optical_gun)
        {
            CelerOpticalGunRunner::Instance().EndOfRunAction();
        }
        else
        {
            celeritas::TrackingManagerIntegration::Instance().EndOfRunAction(run);
        }

        if (!G4Threading::IsMultithreadedApplication() || G4Threading::IsMasterThread())
        {
            this->print_run_configuration(*run);
        }
    }

    void RunAction::print_run_configuration(G4Run const &run) const
    {
        auto const &gun = primary_gun();
        bool const geant_transport = celeritas::getenv("CELER_DISABLE") == "1";

        char const *backend = nullptr;
        if (geant_transport)
        {
            backend = "Geant4 generation + Geant4 transport";
        }
        else if (offload_mode_ == OpticalOffloadMode::optical_gun)
        {
            backend = "Celeritas generation + Celeritas transport";
        }
        else
        {
            backend = "Geant4 generation + Celeritas transport";
        }

        auto const *run_manager = G4RunManager::GetRunManager();
        CELER_ASSERT(run_manager);
        long long const total_photons = static_cast<long long>(run.GetNumberOfEvent()) * gun.num_photons();

        G4cout << G4endl
               << "### Run configuration ###" << G4endl
               << "Backend: " << backend << G4endl
               << "Sensitive detector: " << to_cstring(detector_type_) << G4endl
               << "Events: " << run.GetNumberOfEvent() << G4endl
               << "Worker threads: " << run_manager->GetNumberOfThreads() << G4endl
               << "Celeritas track slots per worker: " << num_track_slots_ << G4endl
               << "Photons per event: " << gun.num_photons() << G4endl
               << "Configured primary photons: " << total_photons << G4endl
               << "Energy: " << gun.energy() / eV << " eV" << G4endl
               << "Spatial mode: " << gun.spatial_mode() << G4endl;

        if (gun.spatial_mode() == "uniform_box")
        {
            G4cout << "Box lower: " << gun.box_lower() / mm << " mm" << G4endl
                   << "Box upper: " << gun.box_upper() / mm << " mm" << G4endl;
        }
        else if (gun.positions().empty())
        {
            G4cout << "Source position: " << gun.position(0) / mm << " mm"
                   << G4endl;
        }
        else
        {
            G4cout << "Source positions: ";
            for (std::size_t i = 0; i < gun.positions().size(); ++i)
            {
                if (i > 0)
                {
                    G4cout << ", ";
                }
                G4cout << gun.positions()[i] / mm << " mm";
            }
            G4cout << G4endl
                   << "Position assignment: "
                   << (gun.distribute_positions()
                           ? "split photons across all points per event"
                           : "cycle one point per event")
                   << G4endl;
        }

        G4cout << "Angular mode: " << gun.angular_mode() << G4endl;
        if (gun.angular_mode() == "fixed")
        {
            G4cout << "Direction (normalized): " << gun.direction().unit()
                   << G4endl;
        }
        G4cout << "Sampling: equivalent distributions and units; random "
                  "samples are backend-specific"
               << G4endl
               << "### End run configuration ###" << G4endl;
    }

    //---------------------------------------------------------------------------//
} // namespace legend

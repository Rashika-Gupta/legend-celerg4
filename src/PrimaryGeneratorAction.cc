//------------------------------- -*- C++ -*- -------------------------------//
// Copyright Celeritas contributors: see top-level COPYRIGHT file for details
// SPDX-License-Identifier: (Apache-2.0 OR MIT)
//---------------------------------------------------------------------------//
//! \file PrimaryGeneratorAction.cc
//! \brief Implementation of the LEGEND optical-photon gun
//---------------------------------------------------------------------------//

#include "PrimaryGeneratorAction.hh"

#include <chrono>
#include <cmath>

// Geant4
#include "G4Event.hh"
#include "G4OpticalPhoton.hh"
#include "G4PhysicalConstants.hh"
#include "G4PrimaryParticle.hh"
#include "G4PrimaryVertex.hh"
#include "G4UIcmdWith3VectorAndUnit.hh"
#include "G4ios.hh"
#include "Randomize.hh"

// Celeritas
#include "corecel/Assert.hh"
#include "corecel/sys/Environment.hh"

namespace legend
{
    namespace
    {
        thread_local PrimaryGeneratorAction *g_instance = nullptr;
        thread_local GenerationTimes g_times;
        thread_local std::chrono::steady_clock::time_point g_generated_at;
        thread_local bool g_awaiting_first_track = false;
        //---------------------------------------------------------------------------//
        //! Sample an isotropic unit direction.
        G4ThreeVector sample_isotropic()
        {
            G4double const cos_theta = 2 * G4UniformRand() - 1;
            G4double const sin_theta = std::sqrt(1 - cos_theta * cos_theta);
            G4double const phi = CLHEP::twopi * G4UniformRand();
            return {sin_theta * std::cos(phi), sin_theta * std::sin(phi), cos_theta};
        }

        //---------------------------------------------------------------------------//
        //! Sample a point uniformly inside an axis-aligned box.
        G4ThreeVector sample_uniform_box(G4ThreeVector const &lower,
                                         G4ThreeVector const &upper)
        {
            return {lower.x() + (upper.x() - lower.x()) * G4UniformRand(),
                    lower.y() + (upper.y() - lower.y()) * G4UniformRand(),
                    lower.z() + (upper.z() - lower.z()) * G4UniformRand()};
        }

        //---------------------------------------------------------------------------//
        //! Sample a random polarization perpendicular to a direction.
        G4ThreeVector sample_polarization(G4ThreeVector const &direction)
        {
            G4ThreeVector const perpendicular = direction.orthogonal().unit();
            G4ThreeVector const parallel = perpendicular.cross(direction).unit();
            G4double const angle = CLHEP::twopi * G4UniformRand();
            return std::cos(angle) * perpendicular + std::sin(angle) * parallel;
        }

        //---------------------------------------------------------------------------//
        //! Default source point that illuminates the selected detector.
        G4ThreeVector default_position(SensitiveDetectorType detector_type)
        {
            switch (detector_type)
            {
            case SensitiveDetectorType::sipm:
                // LAr gap between the fiber tops (z = 349.09 mm) and the
                // face of top SiPM S0102T (z = 349.14 mm), at its center
                return {52.75 * mm, 0, 349.12 * mm};
            case SensitiveDetectorType::fiber:
                // Inside the fiber shroud at the fiber middle; points on the
                // axis lie outside the ORANGE geometry
                return {30 * mm, 0, -325 * mm};
            }
            CELER_ASSERT_UNREACHABLE();
        }

        //---------------------------------------------------------------------------//
        /*!
         * Messenger for \c /legend/gun/addPosition.
         *
         * G4GenericMessenger cannot declare a method taking a 3-vector with
         * a unit, so this command uses its own messenger.
         */
        class AddPositionMessenger final : public G4UImessenger
        {
        public:
            explicit AddPositionMessenger(PrimaryGeneratorAction *gun)
                : gun_(gun),
                  command_(std::make_unique<G4UIcmdWith3VectorAndUnit>(
                      "/legend/gun/addPosition", this))
            {
                command_->SetGuidance(
                    "Append a source point; event i uses point i mod N");
                command_->SetParameterName("x", "y", "z", false);
                command_->SetDefaultUnit("mm");
            }

            void SetNewValue(G4UIcommand *command, G4String value) final
            {
                CELER_EXPECT(command == command_.get());
                gun_->add_position(command_->GetNew3VectorValue(value));
            }

        private:
            PrimaryGeneratorAction *gun_;
            std::unique_ptr<G4UIcmdWith3VectorAndUnit> command_;
        };
    } // namespace

    //---------------------------------------------------------------------------//

    PrimaryGeneratorAction::PrimaryGeneratorAction(
        SensitiveDetectorType detector_type, OpticalOffloadMode offload_mode)
        : offload_mode_(offload_mode), default_position_(default_position(detector_type)), messenger_(std::make_unique<G4GenericMessenger>(
                                                                                               this, "/legend/gun/", "LEGEND optical-photon gun"))
    {
        g_instance = this;

        G4ThreeVector const half_width{0.5 * mm, 0.5 * mm, 0.5 * mm};
        box_lower_ = default_position_ - half_width;
        box_upper_ = default_position_ + half_width;

        messenger_->DeclareProperty(
            "photons", num_photons_, "Optical photons generated per event");
        messenger_->DeclarePropertyWithUnit(
            "energy", "eV", energy_, "Fixed optical photon energy");
        messenger_->DeclarePropertyWithUnit(
            "position", "mm", default_position_,
            "Source point used when no positions were added");
        auto &spatial_mode = messenger_->DeclareProperty(
            "spatialMode",
            spatial_mode_,
            "Photon spatial distribution: point or uniform_box");
        spatial_mode.SetCandidates("point uniform_box");
        messenger_->DeclarePropertyWithUnit(
            "boxLower", "mm", box_lower_, "Lower corner of the uniform box");
        messenger_->DeclarePropertyWithUnit(
            "boxUpper", "mm", box_upper_, "Upper corner of the uniform box");
        messenger_->DeclareMethod("clearPositions",
                                  &PrimaryGeneratorAction::clear_positions,
                                  "Remove all added source points");
        messenger_->DeclareProperty(
            "distributePositions",
            distribute_positions_,
            "Distribute each event's photons across all added positions");
        auto &mode = messenger_->DeclareProperty(
            "angularMode",
            angular_mode_,
            "Photon angular distribution: isotropic or fixed");
        mode.SetCandidates("isotropic fixed");

        messenger_->DeclareProperty(
            "direction", direction_, "Direction vector for fixed angular mode");
        add_position_messenger_ = std::make_unique<AddPositionMessenger>(this);
    }

    //---------------------------------------------------------------------------//

    void PrimaryGeneratorAction::add_position(G4ThreeVector position)
    {
        positions_.push_back(position);
    }

    //---------------------------------------------------------------------------//

    void PrimaryGeneratorAction::clear_positions()
    {
        positions_.clear();
    }

    //---------------------------------------------------------------------------//

    void PrimaryGeneratorAction::validate() const
    {
        CELER_VALIDATE(num_photons_ > 0,
                       << "optical gun photon count must be positive");
        CELER_VALIDATE(energy_ > 0,
                       << "optical gun energy must be positive");
        CELER_VALIDATE(angular_mode_ == "isotropic" || angular_mode_ == "fixed",
                       << "Invalid optical gun angular mode '" << angular_mode_
                       << "'");
        CELER_VALIDATE(angular_mode_ != "fixed" || direction_.mag2() > 0,
                       << "Fixed optical gun direction must be nonzero");
        CELER_VALIDATE(spatial_mode_ == "point"
                           || spatial_mode_ == "uniform_box",
                       << "Invalid optical gun spatial mode '" << spatial_mode_
                       << "'");
        CELER_VALIDATE(spatial_mode_ != "uniform_box"
                           || (box_lower_.x() <= box_upper_.x()
                               && box_lower_.y() <= box_upper_.y()
                               && box_lower_.z() <= box_upper_.z()),
                       << "Uniform-box lower corner must not exceed upper corner");
    }

    //---------------------------------------------------------------------------//

    void PrimaryGeneratorAction::GeneratePrimaries(G4Event *event)
    {
        CELER_EXPECT(event);

        if (offload_mode_ == OpticalOffloadMode::optical_gun && celeritas::getenv("CELER_DISABLE") != "1")
        {
            // Celeritas generates and transports the optical photons itself
            return;
        }

        this->validate();
        bool const fixed = angular_mode_ == "fixed";
        bool const uniform_box = spatial_mode_ == "uniform_box";

        auto const gen_start = std::chrono::steady_clock::now();

        auto add_photons = [this, event, fixed](G4ThreeVector const &pos,
                                                G4int count)
        {
            if (count == 0)
            {
                return;
            }

            auto *vertex = new G4PrimaryVertex(pos, 0);
            for (G4int i = 0; i < count; ++i)
            {
                G4ThreeVector const direction
                    = fixed ? direction_.unit() : sample_isotropic();
                auto *primary
                    = new G4PrimaryParticle(G4OpticalPhoton::Definition());
                primary->SetKineticEnergy(energy_);
                primary->SetMomentumDirection(direction);
                primary->SetPolarization(sample_polarization(direction));
                vertex->SetPrimary(primary);
            }
            event->AddPrimaryVertex(vertex);
        };

        if (uniform_box)
        {
            for (G4int i = 0; i < num_photons_; ++i)
            {
                add_photons(sample_uniform_box(box_lower_, box_upper_), 1);
            }
        }
        else if (distribute_positions_ && !positions_.empty())
        {
            auto const num_positions = static_cast<G4int>(positions_.size());
            G4int const count = num_photons_ / num_positions;
            G4int const remainder = num_photons_ % num_positions;
            for (std::size_t i = 0; i < positions_.size(); ++i)
            {
                add_photons(positions_[i], count + (i < remainder ? 1 : 0));
            }
        }
        else
        {
            add_photons(this->position(event->GetEventID()), num_photons_);
        }

        auto const gen_end = std::chrono::steady_clock::now();
        g_times.seconds += std::chrono::duration<double>(gen_end - gen_start).count();
        g_times.photons += num_photons_;
        g_generated_at = gen_end;
        g_awaiting_first_track = true;

        G4cout << "Event " << event->GetEventID() << ": " << num_photons_
               << " photons of " << energy_ / eV << " eV";
        if (uniform_box)
        {
            G4cout << " uniformly sampled from box " << box_lower_ / mm
                   << " to " << box_upper_ / mm << " mm";
        }
        else
        {
            G4cout << " from "
                   << (distribute_positions_ && !positions_.empty()
                           ? positions_.size()
                           : std::size_t{1})
                   << " source point(s)";
        }
        G4cout << G4endl;
    }

    //---------------------------------------------------------------------------//

    G4ThreeVector const &PrimaryGeneratorAction::position(G4int event_id) const
    {
        if (positions_.empty())
        {
            return default_position_;
        }
        return positions_[static_cast<std::size_t>(event_id) % positions_.size()];
    }

    //---------------------------------------------------------------------------//

    PrimaryGeneratorAction &primary_gun()
    {
        CELER_ENSURE(g_instance);
        return *g_instance;
    }

    //---------------------------------------------------------------------------//

    GenerationTimes &generation_times()
    {
        return g_times;
    }

    //---------------------------------------------------------------------------//

    void mark_first_track()
    {
        if (!g_awaiting_first_track)
        {
            return;
        }
        g_awaiting_first_track = false;
        g_times.convert_seconds += std::chrono::duration<double>(
                                       std::chrono::steady_clock::now() - g_generated_at)
                                       .count();
    }

    //---------------------------------------------------------------------------//
} // namespace legend

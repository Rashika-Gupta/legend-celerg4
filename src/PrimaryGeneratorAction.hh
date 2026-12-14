//------------------------------- -*- C++ -*- -------------------------------//
// Copyright Celeritas contributors: see top-level COPYRIGHT file for details
// SPDX-License-Identifier: (Apache-2.0 OR MIT)
//---------------------------------------------------------------------------//
//! \file PrimaryGeneratorAction.hh
//! \brief Definition of the LEGEND optical-photon gun
//---------------------------------------------------------------------------//
#pragma once

#include <memory>
#include <vector>

// Geant4
#include "G4GenericMessenger.hh"
#include "G4SystemOfUnits.hh"
#include "G4ThreeVector.hh"
#include "G4UImessenger.hh"
#include "G4VUserPrimaryGeneratorAction.hh"

#include "DetectorConstruction.hh"
#include "OpticalOffloadMode.hh"

class G4Event;

namespace legend
{
  //---------------------------------------------------------------------------//
  /*!
   * Fire fixed-energy optical photons from a list of source points.
   *
   * Photon directions can be sampled isotropically or fixed to a configured
   * direction with \c /legend/gun/angularMode.
   *
   * Event \em i uses source position <em>i mod N</em>, so a run of
   * <em>k N</em> events visits every position \em k times. Positions are added
   * with \c /legend/gun/addPosition; with none, \c /legend/gun/position is used.
   * Its default depends on the sensitive detector: inside the shroud at the
   * fiber middle for fibers, or just below top SiPM S0102T for SiPMs.
   */
  class PrimaryGeneratorAction final : public G4VUserPrimaryGeneratorAction
  {
  public:
    PrimaryGeneratorAction(SensitiveDetectorType detector_type,
                           OpticalOffloadMode offload_mode);

    //! Generate the optical photons for one Geant4 event.
    void GeneratePrimaries(G4Event *event) final;

    //! Validate the shared Geant4/Celeritas source configuration.
    void validate() const;

    //! Append a source point (messenger command).
    void add_position(G4ThreeVector position);

    //! Remove all added source points (messenger command).
    void clear_positions();

    //! Whether every event distributes photons across all source points.
    bool distribute_positions() const { return distribute_positions_; }

    //! Number of explicitly configured source points.
    std::size_t num_positions() const { return positions_.size(); }

    //! Explicitly configured source points.
    std::vector<G4ThreeVector> const &positions() const { return positions_; }

    //! Photon count used to configure the gun (messenger-configurable).
    G4int num_photons() const { return num_photons_; }

    //! Fixed photon energy used to configure the gun (messenger-configurable).
    G4double energy() const { return energy_; }

    //! Source point used by an event.
    G4ThreeVector const &position(G4int event_id) const;

    //! Angular mode used to configure the gun.
    G4String const &angular_mode() const { return angular_mode_; }

    //! Direction used when the angular mode is fixed.
    G4ThreeVector const &direction() const { return direction_; }

    //! Spatial distribution used to configure the gun.
    G4String const &spatial_mode() const { return spatial_mode_; }

    //! Lower corner used when the spatial mode is uniform_box.
    G4ThreeVector const &box_lower() const { return box_lower_; }

    //! Upper corner used when the spatial mode is uniform_box.
    G4ThreeVector const &box_upper() const { return box_upper_; }

  private:
    OpticalOffloadMode offload_mode_;
    G4int num_photons_{1000};
    G4double energy_{9.69 * eV}; // 128 nm LAr scintillation
    G4ThreeVector default_position_;
    std::vector<G4ThreeVector> positions_;
    std::unique_ptr<G4GenericMessenger> messenger_;
    std::unique_ptr<G4UImessenger> add_position_messenger_;
    G4String angular_mode_{"isotropic"};
    G4ThreeVector direction_{0, 0, 1};
    G4String spatial_mode_{"point"};
    G4ThreeVector box_lower_;
    G4ThreeVector box_upper_;
    bool distribute_positions_{false};
  };

  //---------------------------------------------------------------------------//
  /*!
   * Return the current thread's optical-photon gun.
   *
   * Used by the optical-gun Celeritas setup to reuse the same
   * messenger-configurable photon count, energy, and position as the Geant4
   * gun. Valid once \c ActionInitialization::Build has constructed the action.
   */
  PrimaryGeneratorAction &primary_gun();

  //---------------------------------------------------------------------------//
  //! Accumulated Geant4 primary-generation timings on this thread.
  struct GenerationTimes
  {
    double seconds{0};         //!< Sampling and G4PrimaryParticle creation
    double convert_seconds{0}; //!< Primary-to-track conversion until first track
    long photons{0};
  };

  GenerationTimes &generation_times();

  //! Close the conversion timer when the first track of an event starts.
  void mark_first_track();

  //---------------------------------------------------------------------------//
} // namespace legend

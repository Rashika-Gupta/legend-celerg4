#include "SipmSurface.hh"

#include <cstddef>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "G4LogicalBorderSurface.hh"
#include "G4LogicalVolume.hh"
#include "G4Material.hh"
#include "G4MaterialPropertiesTable.hh"
#include "G4OpticalSurface.hh"
#include "G4VPhysicalVolume.hh"
#include "corecel/Assert.hh"
#include "corecel/io/Logger.hh"

namespace legend
{

    void SetEffectiveSipmEfficiency()
    {
        std::unordered_map<G4MaterialPropertiesTable *, const G4Material *> converted;

        for (const auto &entry : *G4LogicalBorderSurface::GetSurfaceTable())
        {
            const auto *border = entry.second;
            auto *surface = dynamic_cast<G4OpticalSurface *>(border->GetSurfaceProperty());
            if (!surface || surface->GetName().find("sipm_silicon") == std::string::npos)
            {
                continue;
            }

            auto *table = surface->GetMaterialPropertiesTable();
            const auto *incident = border->GetVolume1()->GetLogicalVolume()->GetMaterial();
            CELER_VALIDATE(table && incident,
                           << "incomplete SiPM border " << border->GetName());

            const auto [previous, inserted] = converted.emplace(table, incident);
            CELER_VALIDATE(inserted || previous->second == incident,
                           << "SiPM table shared by different incident materials on "
                           << surface->GetName());
            if (!inserted)
            {
                continue;
            }

            const auto *incident_table = incident->GetMaterialPropertiesTable();
            const auto *n0 = incident_table ? incident_table->GetProperty("RINDEX") : nullptr;
            const auto *n = table->GetProperty("REALRINDEX");
            const auto *k = table->GetProperty("IMAGINARYRINDEX");
            const auto *efficiency = table->GetProperty("EFFICIENCY");
            CELER_VALIDATE(n0 && n && k && efficiency,
                           << "missing optical properties on " << surface->GetName());

            std::set<double> grid;
            for (const auto *property : {n0, n, k, efficiency})
            {
                for (std::size_t i = 0; i < property->GetVectorLength(); ++i)
                {
                    grid.insert(property->Energy(i));
                }
            }

            const std::vector<double> energies(grid.begin(), grid.end());
            const std::vector<double> zeros(energies.size(), 0.0);
            std::vector<double> effective_efficiency;
            effective_efficiency.reserve(energies.size());

            for (double energy : energies)
            {
                const double index = n->Value(energy);
                const double incident_index = n0->Value(energy);
                const double extinction = k->Value(energy);
                const double difference = index - incident_index;
                const double sum = index + incident_index;
                const double k_squared = extinction * extinction;

                // Fresnel reflectivity at normal incidence.
                const double reflectivity =
                    (difference * difference + k_squared) / (sum * sum + k_squared);
                effective_efficiency.push_back(
                    (1.0 - reflectivity) * efficiency->Value(energy));
            }

            for (const char *key : {"REALRINDEX", "IMAGINARYRINDEX", "REFLECTIVITY",
                                    "TRANSMITTANCE", "EFFICIENCY"})
            {
                table->RemoveProperty(key);
            }
            table->AddProperty("REFLECTIVITY", energies, zeros);
            table->AddProperty("TRANSMITTANCE", energies, zeros);
            table->AddProperty("EFFICIENCY", energies, effective_efficiency);
        }

        CELER_VALIDATE(!converted.empty(), << "no SiPM border surfaces found");
        CELER_LOG(warning) << "SiPMs use effective efficiency with zero reflectivity.";
    }

} // namespace legend
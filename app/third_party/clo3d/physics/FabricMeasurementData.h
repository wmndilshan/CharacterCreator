#pragma once

#include "../validation/Validators.h"
#include <nlohmann/json.hpp>

#include <string>
#include <vector>
#include <cmath>
#include <algorithm>
#include <fstream>
#include <sstream>
#include <set>

namespace clo3d {

// ============================================================================
// Unit Conversion Engine
// ============================================================================

struct UnitConverter {
    // Areal density -> kg/m^2
    static bool toKgPerM2(float val, const std::string& unit, float& out) {
        if (unit == "kg/m2" || unit == "kg/m^2") { out = val; return true; }
        if (unit == "g/m2" || unit == "g/m^2" || unit == "gsm" || unit == "GSM") { out = val * 1e-3f; return true; }
        return false;
    }

    // Length -> meters
    static bool toMeters(float val, const std::string& unit, float& out) {
        if (unit == "m") { out = val; return true; }
        if (unit == "mm") { out = val * 1e-3f; return true; }
        if (unit == "cm") { out = val * 1e-2f; return true; }
        return false;
    }

    // Force -> Newtons
    static bool toNewtons(float val, const std::string& unit, float& out) {
        if (unit == "N") { out = val; return true; }
        if (unit == "cN") { out = val * 0.01f; return true; }
        if (unit == "gf") { out = val * 0.00980665f; return true; }
        return false;
    }

    // Line tension / tensile stiffness -> N/m
    static bool toNPerM(float val, const std::string& unit, float& out) {
        if (unit == "N/m") { out = val; return true; }
        if (unit == "gf/cm") { out = val * 0.980665f; return true; }
        if (unit == "N/cm") { out = val * 100.0f; return true; }
        return false;
    }

    // Bending rigidity -> N*m
    static bool toNm(float val, const std::string& unit, float& out) {
        if (unit == "N*m" || unit == "Nm" || unit == "N*m2/m") { out = val; return true; }
        if (unit == "uN*m" || unit == "microN*m") { out = val * 1e-6f; return true; }
        if (unit == "gf*cm2/cm" || unit == "gf*cm") { out = val * 9.80665e-7f; return true; }
        return false;
    }
};

// ============================================================================
// Measurement Data Structures
// ============================================================================

struct PhysicalQuantity {
    float value = 0.0f;
    std::string unit;
    std::string testMethod;
    float tolerance = 0.0f;

    bool isValid() const {
        return !unit.empty() && !std::isnan(value) && !std::isinf(value);
    }
};

struct TensileDataPoint {
    float strain = 0.0f;             // Engineering strain (e.g. 0.05 = 5%)
    float force_N = 0.0f;            // Raw force in Newtons
    float lineTension_N_m = 0.0f;    // Force per unit specimen width (N/m)
};

struct DirectionalTensileData {
    std::string direction;           // "warp", "weft", "bias_45"
    std::string testMethod;          // "ASTM_D5035", "KES_FB1_TENSILE", "ISO_13934_1"
    PhysicalQuantity gaugeLength;    // e.g. 100 mm for ASTM D5035
    PhysicalQuantity specimenWidth;  // e.g. 50 mm for ASTM D5035
    PhysicalQuantity crossheadSpeed; // e.g. 50 mm/min
    std::string clampType;           // e.g. "pneumatic_rubber_faced"
    std::vector<TensileDataPoint> rawCurve; // Unaltered raw measured observation curve
    std::vector<TensileDataPoint> derivedFittedCurve; // Separate derived artifact
    float initialTangentModulus_N_m = 0.0f;
    float secantModulus5pct_N_m = 0.0f;
    float maximumForce_N = 0.0f;
    float elongationAtBreakPct = 0.0f;
};

struct DirectionalBendingData {
    std::string direction;           // "warp", "weft"
    std::string testMethod;          // "ASTM_D1388_OPTION_A", "KES_FB2_BENDING"
    PhysicalQuantity specimenWidth;  // e.g. 25 mm for ASTM D1388
    PhysicalQuantity specimenLength; // e.g. 200 mm
    PhysicalQuantity inclineAngle;   // e.g. 41.5 deg for ASTM D1388
    std::vector<float> rawOverhangReadings_mm; // Raw individual test observations (face up/down, ends)
    PhysicalQuantity overhangLength; // Mean overhang length for ASTM D1388 cantilever
    PhysicalQuantity bendingLength;  // c = overhangLength / 2
    PhysicalQuantity flexuralRigidity; // B in N*m
    PhysicalQuantity hysteresis2HB;    // Bending hysteresis in N*m/m (if KES)
};

struct ShearData {
    std::string testMethod;          // "KES_FB3_SHEAR", "BIAS_EXTENSION"
    PhysicalQuantity shearRigidity;  // G in N/m
    PhysicalQuantity hysteresis2HG;  // Shear hysteresis in N/m
};

// Friction against another surface (optional; "skin", "fabric", ...): a dimensionless coefficient.
struct FrictionData {
    std::string against;
    std::string testMethod;
    float coefficient = 0.0f;
};

struct EnvironmentalConditions {
    float temperature_C = 20.0f;
    float relativeHumidityPct = 65.0f;
    std::string standard = "ISO_139";
    float conditioningDurationHours = 24.0f;
};

struct ProvenanceData {
    // "REAL_PHYSICAL_MEASUREMENT", "SYNTHETIC_SIMULATED", "PUBLISHED_LITERATURE_SUMMARY", "ILLUSTRATIVE_SYNTHETIC_FIXTURE"
    std::string dataOrigin = "ILLUSTRATIVE_SYNTHETIC_FIXTURE";
    std::string laboratoryOrSource;
    std::string laboratoryAccreditation; // e.g. "ISO/IEC 17025"
    std::string operatorName;
    std::string measurementDateISO8601;
    std::string instrumentDetails;
    std::string calibrationCertificateRef; // Calibration certificate ID
    std::string testProtocolVersion;       // e.g. "ASTM_D5035-11(2019)"
    float uncertaintyPct = 0.0f;
    std::string license = "Proprietary-Internal";
    std::string usageRestrictions;
    std::string provenanceAudit = "UNVERIFIED";
    bool provenanceVerified = false;
    std::string auditStatus = "UNVERIFIED";
    std::string auditReason;
};

struct FabricSpecimenRecord {
    std::string schemaVersion = "1.0.0";
    std::string specimenId;
    std::string name;
    std::string fabricConstruction;  // "woven", "knit", "nonwoven"
    std::string weaveKnitType;       // e.g. "3/1_twill", "plain_weave", "single_jersey"
    std::vector<std::pair<std::string, float>> fiberComposition; // [("cotton", 0.95), ("elastane", 0.05)]

    PhysicalQuantity arealDensity;   // e.g. 240 g/m^2
    PhysicalQuantity thickness;      // e.g. 0.45 mm
    EnvironmentalConditions environment;

    std::vector<DirectionalTensileData> tensile;
    std::vector<DirectionalBendingData> bending;
    ShearData shear;
    std::vector<FrictionData> friction;
    ProvenanceData provenance;

    // Classification helpers
    bool isRealPhysicalMeasurement() const {
        return provenance.dataOrigin == "REAL_PHYSICAL_MEASUREMENT";
    }

    bool canClaimPhysicalValidation() const {
        return isRealPhysicalMeasurement() &&
               provenance.provenanceVerified &&
               !provenance.laboratoryOrSource.empty() &&
               !provenance.calibrationCertificateRef.empty() &&
               provenance.auditStatus == "VERIFIED";
    }
};

// ============================================================================
// Ingestion Parser and Validator
// ============================================================================

class FabricMeasurementParser {
public:
    // Validates a parsed record against schema requirements, physical constraints, and units
    static ValidationResult validate(const FabricSpecimenRecord& record) {
        ValidationResult result;
        result.valid = true;

        auto addErr = [&](const std::string& code, const std::string& msg) {
            result.valid = false;
            result.issues.push_back({code, IssueSeverity::ERR, msg, record.specimenId});
        };

        // 1. Schema version
        if (record.schemaVersion.empty() || record.schemaVersion != "1.0.0") {
            addErr("ERR_INVALID_SCHEMA_VERSION", "Unsupported schema version '" + record.schemaVersion + "'; expected '1.0.0'");
        }

        // 2. Specimen identity
        if (record.specimenId.empty()) {
            addErr("ERR_MISSING_SPECIMEN_ID", "Specimen ID cannot be empty.");
        }

        // 3. Provenance and anti-fabrication
        if (record.provenance.dataOrigin.empty()) {
            addErr("ERR_MISSING_PROVENANCE_ORIGIN", "Data origin must be explicitly declared.");
        } else {
            static const std::set<std::string> validOrigins = {
                "REAL_PHYSICAL_MEASUREMENT",
                "SYNTHETIC_SIMULATED",
                "PUBLISHED_LITERATURE_SUMMARY",
                "ILLUSTRATIVE_SYNTHETIC_FIXTURE"
            };
            if (validOrigins.find(record.provenance.dataOrigin) == validOrigins.end()) {
                addErr("ERR_UNKNOWN_DATA_ORIGIN", "Data origin '" + record.provenance.dataOrigin + "' is invalid.");
            }
        }

        // 4. Areal density validation
        if (record.arealDensity.unit.empty()) {
            addErr("ERR_MISSING_UNIT_AREAL_DENSITY", "Areal density is missing required unit specification.");
        } else {
            float converted = 0.0f;
            if (!UnitConverter::toKgPerM2(record.arealDensity.value, record.arealDensity.unit, converted)) {
                addErr("ERR_INVALID_UNIT_AREAL_DENSITY", "Unrecognized areal density unit '" + record.arealDensity.unit + "'.");
            } else if (converted <= 0.0f || std::isnan(converted) || std::isinf(converted)) {
                addErr("ERR_NON_PHYSICAL_AREAL_DENSITY", "Areal density must be strictly positive and finite.");
            }
        }

        // 5. Thickness validation
        if (record.thickness.unit.empty()) {
            addErr("ERR_MISSING_UNIT_THICKNESS", "Thickness is missing required unit specification.");
        } else {
            float converted = 0.0f;
            if (!UnitConverter::toMeters(record.thickness.value, record.thickness.unit, converted)) {
                addErr("ERR_INVALID_UNIT_THICKNESS", "Unrecognized thickness unit '" + record.thickness.unit + "'.");
            } else if (converted <= 0.0f || std::isnan(converted) || std::isinf(converted)) {
                addErr("ERR_NON_PHYSICAL_THICKNESS", "Thickness must be strictly positive and finite.");
            }
        }

        // 6. Tensile directional data validation
        for (const auto& t : record.tensile) {
            if (t.direction.empty()) {
                addErr("ERR_MISSING_TENSILE_DIRECTION", "Tensile direction cannot be empty.");
            }
            if (!t.gaugeLength.unit.empty()) {
                float gM = 0.0f;
                if (!UnitConverter::toMeters(t.gaugeLength.value, t.gaugeLength.unit, gM) || gM <= 0.0f) {
                    addErr("ERR_INVALID_GAUGE_LENGTH", "Tensile gauge length has invalid unit or non-positive value.");
                }
            }
            if (!t.specimenWidth.unit.empty()) {
                float wM = 0.0f;
                if (!UnitConverter::toMeters(t.specimenWidth.value, t.specimenWidth.unit, wM) || wM <= 0.0f) {
                    addErr("ERR_INVALID_SPECIMEN_WIDTH", "Tensile specimen width has invalid unit or non-positive value.");
                }
            }
            // Check raw curve points
            for (size_t i = 0; i < t.rawCurve.size(); ++i) {
                const auto& pt = t.rawCurve[i];
                if (std::isnan(pt.strain) || std::isinf(pt.strain) ||
                    std::isnan(pt.force_N) || std::isinf(pt.force_N)) {
                    addErr("ERR_NON_FINITE_TENSILE_POINT", "Tensile curve point contains non-finite strain or force at index " + std::to_string(i));
                }
            }
        }

        // Shear and friction (optional)
        if (!record.shear.shearRigidity.unit.empty()) {
            float g = 0.0f;
            if (!UnitConverter::toNPerM(record.shear.shearRigidity.value, record.shear.shearRigidity.unit, g) || !(g > 0.0f) || std::isinf(g))
                addErr("ERR_INVALID_SHEAR_RIGIDITY", "Shear rigidity has an invalid unit or a non-positive value.");
        }
        for (const auto& f : record.friction)
            if (f.against.empty() || !(f.coefficient > 0.0f) || f.coefficient > 3.0f)
                addErr("ERR_INVALID_FRICTION", "A friction reading needs the surface it was measured against and a coefficient above 0 (at most 3).");

        // 7. Bending directional data validation
        for (const auto& b : record.bending) {
            if (b.direction.empty()) {
                addErr("ERR_MISSING_BENDING_DIRECTION", "Bending direction cannot be empty.");
            }
            if (!b.flexuralRigidity.unit.empty()) {
                float bNm = 0.0f;
                if (!UnitConverter::toNm(b.flexuralRigidity.value, b.flexuralRigidity.unit, bNm) || bNm < 0.0f) {
                    addErr("ERR_INVALID_FLEXURAL_RIGIDITY", "Flexural rigidity has invalid unit or negative value.");
                }
            }
        }

        return result;
    }

    // Parses JSON string into FabricSpecimenRecord
    static bool parseJSON(const std::string& jsonString, FabricSpecimenRecord& outRecord, ValidationResult& outIssues) {
        nlohmann::json j;
        try {
            j = nlohmann::json::parse(jsonString);
        } catch (const std::exception& e) {
            outIssues.valid = false;
            outIssues.issues.push_back({"ERR_JSON_SYNTAX", IssueSeverity::ERR, std::string("JSON parsing error: ") + e.what(), ""});
            return false;
        }

        outRecord = FabricSpecimenRecord{};

        if (j.contains("schema_version") && j["schema_version"].is_string()) {
            outRecord.schemaVersion = j["schema_version"];
        } else {
            outRecord.schemaVersion = "";
        }

        if (j.contains("specimen_id") && j["specimen_id"].is_string()) {
            outRecord.specimenId = j["specimen_id"];
        }
        if (j.contains("name") && j["name"].is_string()) {
            outRecord.name = j["name"];
        }
        if (j.contains("fabric_construction") && j["fabric_construction"].is_string()) {
            outRecord.fabricConstruction = j["fabric_construction"];
        }
        if (j.contains("weave_knit_type") && j["weave_knit_type"].is_string()) {
            outRecord.weaveKnitType = j["weave_knit_type"];
        }

        // Fiber composition
        if (j.contains("fiber_composition") && j["fiber_composition"].is_array()) {
            for (const auto& fc : j["fiber_composition"]) {
                if (fc.contains("fiber") && fc.contains("fraction")) {
                    outRecord.fiberComposition.push_back({fc["fiber"], fc["fraction"].get<float>()});
                }
            }
        }

        // Physical dimensions
        auto parseQuantity = [](const nlohmann::json& qj) -> PhysicalQuantity {
            PhysicalQuantity q;
            if (qj.contains("value") && qj["value"].is_number()) q.value = qj["value"].get<float>();
            if (qj.contains("unit") && qj["unit"].is_string()) q.unit = qj["unit"];
            if (qj.contains("method") && qj["method"].is_string()) q.testMethod = qj["method"];
            if (qj.contains("tolerance") && qj["tolerance"].is_number()) q.tolerance = qj["tolerance"].get<float>();
            return q;
        };

        if (j.contains("areal_density") && j["areal_density"].is_object()) {
            outRecord.arealDensity = parseQuantity(j["areal_density"]);
        }
        if (j.contains("thickness") && j["thickness"].is_object()) {
            outRecord.thickness = parseQuantity(j["thickness"]);
        }

        // Environmental conditions
        if (j.contains("environmental_conditions") && j["environmental_conditions"].is_object()) {
            const auto& ej = j["environmental_conditions"];
            if (ej.contains("temperature_C") && ej["temperature_C"].is_number())
                outRecord.environment.temperature_C = ej["temperature_C"].get<float>();
            if (ej.contains("relative_humidity_pct") && ej["relative_humidity_pct"].is_number())
                outRecord.environment.relativeHumidityPct = ej["relative_humidity_pct"].get<float>();
            if (ej.contains("standard") && ej["standard"].is_string())
                outRecord.environment.standard = ej["standard"];
        }

        // Provenance
        if (j.contains("provenance") && j["provenance"].is_object()) {
            const auto& pj = j["provenance"];
            if (pj.contains("data_origin") && pj["data_origin"].is_string())
                outRecord.provenance.dataOrigin = pj["data_origin"];
            if (pj.contains("laboratory_or_source") && pj["laboratory_or_source"].is_string())
                outRecord.provenance.laboratoryOrSource = pj["laboratory_or_source"];
            if (pj.contains("laboratory_accreditation") && pj["laboratory_accreditation"].is_string())
                outRecord.provenance.laboratoryAccreditation = pj["laboratory_accreditation"];
            if (pj.contains("operator") && pj["operator"].is_string())
                outRecord.provenance.operatorName = pj["operator"];
            if (pj.contains("measurement_date") && pj["measurement_date"].is_string())
                outRecord.provenance.measurementDateISO8601 = pj["measurement_date"];
            if (pj.contains("instrument_details") && pj["instrument_details"].is_string())
                outRecord.provenance.instrumentDetails = pj["instrument_details"];
            if (pj.contains("calibration_certificate_ref") && pj["calibration_certificate_ref"].is_string())
                outRecord.provenance.calibrationCertificateRef = pj["calibration_certificate_ref"];
            if (pj.contains("test_protocol_version") && pj["test_protocol_version"].is_string())
                outRecord.provenance.testProtocolVersion = pj["test_protocol_version"];
            if (pj.contains("license") && pj["license"].is_string())
                outRecord.provenance.license = pj["license"];
            if (pj.contains("usage_restrictions") && pj["usage_restrictions"].is_string())
                outRecord.provenance.usageRestrictions = pj["usage_restrictions"];
            if (pj.contains("provenance_audit") && pj["provenance_audit"].is_string())
                outRecord.provenance.provenanceAudit = pj["provenance_audit"];
            if (pj.contains("audit_status") && pj["audit_status"].is_string())
                outRecord.provenance.auditStatus = pj["audit_status"];
            if (pj.contains("audit_reason") && pj["audit_reason"].is_string())
                outRecord.provenance.auditReason = pj["audit_reason"];
            if (pj.contains("provenance_verified") && pj["provenance_verified"].is_boolean()) {
                outRecord.provenance.provenanceVerified = pj["provenance_verified"].get<bool>();
            } else {
                outRecord.provenance.provenanceVerified = (outRecord.provenance.dataOrigin == "REAL_PHYSICAL_MEASUREMENT" &&
                                                           outRecord.provenance.provenanceAudit != "UNVERIFIED" &&
                                                           outRecord.provenance.provenanceAudit.find("UNVERIFIED") == std::string::npos);
            }
        }

        // Tensile measurements
        if (j.contains("tensile_measurements") && j["tensile_measurements"].is_array()) {
            for (const auto& tj : j["tensile_measurements"]) {
                DirectionalTensileData td;
                if (tj.contains("direction") && tj["direction"].is_string()) td.direction = tj["direction"];
                if (tj.contains("test_method") && tj["test_method"].is_string()) td.testMethod = tj["test_method"];
                if (tj.contains("gauge_length") && tj["gauge_length"].is_object()) td.gaugeLength = parseQuantity(tj["gauge_length"]);
                if (tj.contains("specimen_width") && tj["specimen_width"].is_object()) td.specimenWidth = parseQuantity(tj["specimen_width"]);
                if (tj.contains("crosshead_speed") && tj["crosshead_speed"].is_object()) td.crossheadSpeed = parseQuantity(tj["crosshead_speed"]);
                if (tj.contains("clamp_type") && tj["clamp_type"].is_string()) td.clampType = tj["clamp_type"];

                if (tj.contains("raw_curve") && tj["raw_curve"].is_array()) {
                    for (const auto& ptj : tj["raw_curve"]) {
                        TensileDataPoint pt;
                        if (ptj.contains("strain")) pt.strain = ptj["strain"].get<float>();
                        if (ptj.contains("force_N")) pt.force_N = ptj["force_N"].get<float>();
                        if (ptj.contains("line_tension_N_m")) pt.lineTension_N_m = ptj["line_tension_N_m"].get<float>();
                        td.rawCurve.push_back(pt);
                    }
                }
                if (tj.contains("derived_fitted_curve") && tj["derived_fitted_curve"].is_array()) {
                    for (const auto& ptj : tj["derived_fitted_curve"]) {
                        TensileDataPoint pt;
                        if (ptj.contains("strain")) pt.strain = ptj["strain"].get<float>();
                        if (ptj.contains("force_N")) pt.force_N = ptj["force_N"].get<float>();
                        if (ptj.contains("line_tension_N_m")) pt.lineTension_N_m = ptj["line_tension_N_m"].get<float>();
                        td.derivedFittedCurve.push_back(pt);
                    }
                }
                if (tj.contains("initial_tangent_modulus_N_m")) td.initialTangentModulus_N_m = tj["initial_tangent_modulus_N_m"].get<float>();
                if (tj.contains("secant_modulus_5pct_N_m")) td.secantModulus5pct_N_m = tj["secant_modulus_5pct_N_m"].get<float>();
                outRecord.tensile.push_back(td);
            }
        }

        // Bending measurements
        if (j.contains("bending_measurements") && j["bending_measurements"].is_array()) {
            for (const auto& bj : j["bending_measurements"]) {
                DirectionalBendingData bd;
                if (bj.contains("direction") && bj["direction"].is_string()) bd.direction = bj["direction"];
                if (bj.contains("test_method") && bj["test_method"].is_string()) bd.testMethod = bj["test_method"];
                if (bj.contains("specimen_width") && bj["specimen_width"].is_object()) bd.specimenWidth = parseQuantity(bj["specimen_width"]);
                if (bj.contains("specimen_length") && bj["specimen_length"].is_object()) bd.specimenLength = parseQuantity(bj["specimen_length"]);
                if (bj.contains("incline_angle") && bj["incline_angle"].is_object()) bd.inclineAngle = parseQuantity(bj["incline_angle"]);
                if (bj.contains("raw_overhang_readings_mm") && bj["raw_overhang_readings_mm"].is_array()) {
                    for (const auto& rj : bj["raw_overhang_readings_mm"]) {
                        if (rj.is_number()) bd.rawOverhangReadings_mm.push_back(rj.get<float>());
                    }
                }
                if (bj.contains("overhang_length") && bj["overhang_length"].is_object()) bd.overhangLength = parseQuantity(bj["overhang_length"]);
                if (bj.contains("bending_length") && bj["bending_length"].is_object()) bd.bendingLength = parseQuantity(bj["bending_length"]);
                if (bj.contains("flexural_rigidity") && bj["flexural_rigidity"].is_object()) bd.flexuralRigidity = parseQuantity(bj["flexural_rigidity"]);
                if (bj.contains("hysteresis_2HB") && bj["hysteresis_2HB"].is_object()) bd.hysteresis2HB = parseQuantity(bj["hysteresis_2HB"]);
                outRecord.bending.push_back(bd);
            }
        }

        // Shear and friction measurements (optional)
        if (j.contains("shear_measurement") && j["shear_measurement"].is_object()) {
            const auto& sj = j["shear_measurement"];
            if (sj.contains("test_method") && sj["test_method"].is_string()) outRecord.shear.testMethod = sj["test_method"];
            if (sj.contains("shear_rigidity") && sj["shear_rigidity"].is_object()) outRecord.shear.shearRigidity = parseQuantity(sj["shear_rigidity"]);
            if (sj.contains("hysteresis_2HG") && sj["hysteresis_2HG"].is_object()) outRecord.shear.hysteresis2HG = parseQuantity(sj["hysteresis_2HG"]);
        }
        if (j.contains("friction_measurements") && j["friction_measurements"].is_array()) {
            for (const auto& fj : j["friction_measurements"]) {
                if (!fj.is_object()) continue;
                FrictionData fd;
                if (fj.contains("against") && fj["against"].is_string()) fd.against = fj["against"];
                if (fj.contains("test_method") && fj["test_method"].is_string()) fd.testMethod = fj["test_method"];
                if (fj.contains("coefficient") && fj["coefficient"].is_number()) fd.coefficient = fj["coefficient"].get<float>();
                outRecord.friction.push_back(fd);
            }
        }

        outIssues = validate(outRecord);
        return outIssues.valid;
    }

    // Serializes FabricSpecimenRecord back to canonical JSON
    static nlohmann::json serializeToJSON(const FabricSpecimenRecord& r) {
        nlohmann::json j;
        j["$schema"] = "https://clo3d.internal/schemas/fabric_measurement_v1.json";
        j["schema_version"] = r.schemaVersion;
        j["specimen_id"] = r.specimenId;
        j["name"] = r.name;
        j["fabric_construction"] = r.fabricConstruction;
        j["weave_knit_type"] = r.weaveKnitType;

        nlohmann::json fcArr = nlohmann::json::array();
        for (const auto& fc : r.fiberComposition) {
            fcArr.push_back({{"fiber", fc.first}, {"fraction", fc.second}});
        }
        j["fiber_composition"] = fcArr;

        auto dumpQuantity = [](const PhysicalQuantity& q) -> nlohmann::json {
            nlohmann::json qj;
            qj["value"] = q.value;
            qj["unit"] = q.unit;
            if (!q.testMethod.empty()) qj["method"] = q.testMethod;
            if (q.tolerance > 0.0f) qj["tolerance"] = q.tolerance;
            return qj;
        };

        j["areal_density"] = dumpQuantity(r.arealDensity);
        j["thickness"] = dumpQuantity(r.thickness);
        j["environmental_conditions"] = {
            {"temperature_C", r.environment.temperature_C},
            {"relative_humidity_pct", r.environment.relativeHumidityPct},
            {"standard", r.environment.standard}
        };

        j["provenance"] = {
            {"data_origin", r.provenance.dataOrigin},
            {"laboratory_or_source", r.provenance.laboratoryOrSource},
            {"operator", r.provenance.operatorName},
            {"measurement_date", r.provenance.measurementDateISO8601},
            {"instrument_details", r.provenance.instrumentDetails},
            {"license", r.provenance.license},
            {"usage_restrictions", r.provenance.usageRestrictions},
            {"provenance_audit", r.provenance.provenanceAudit},
            {"provenance_verified", r.provenance.provenanceVerified}
        };
        if (!r.provenance.laboratoryAccreditation.empty()) j["provenance"]["laboratory_accreditation"] = r.provenance.laboratoryAccreditation;
        if (!r.provenance.calibrationCertificateRef.empty()) j["provenance"]["calibration_certificate_ref"] = r.provenance.calibrationCertificateRef;
        if (!r.provenance.testProtocolVersion.empty()) j["provenance"]["test_protocol_version"] = r.provenance.testProtocolVersion;
        if (!r.provenance.auditStatus.empty()) j["provenance"]["audit_status"] = r.provenance.auditStatus;
        if (!r.provenance.auditReason.empty()) j["provenance"]["audit_reason"] = r.provenance.auditReason;

        nlohmann::json tArr = nlohmann::json::array();
        for (const auto& td : r.tensile) {
            nlohmann::json tj;
            tj["direction"] = td.direction;
            tj["test_method"] = td.testMethod;
            tj["gauge_length"] = dumpQuantity(td.gaugeLength);
            tj["specimen_width"] = dumpQuantity(td.specimenWidth);
            if (!td.crossheadSpeed.unit.empty()) tj["crosshead_speed"] = dumpQuantity(td.crossheadSpeed);
            if (!td.clampType.empty()) tj["clamp_type"] = td.clampType;
            nlohmann::json pts = nlohmann::json::array();
            for (const auto& pt : td.rawCurve) {
                pts.push_back({{"strain", pt.strain}, {"force_N", pt.force_N}, {"line_tension_N_m", pt.lineTension_N_m}});
            }
            tj["raw_curve"] = pts;
            if (!td.derivedFittedCurve.empty()) {
                nlohmann::json dpts = nlohmann::json::array();
                for (const auto& pt : td.derivedFittedCurve) {
                    dpts.push_back({{"strain", pt.strain}, {"force_N", pt.force_N}, {"line_tension_N_m", pt.lineTension_N_m}});
                }
                tj["derived_fitted_curve"] = dpts;
            }
            tj["initial_tangent_modulus_N_m"] = td.initialTangentModulus_N_m;
            tj["secant_modulus_5pct_N_m"] = td.secantModulus5pct_N_m;
            tArr.push_back(tj);
        }
        j["tensile_measurements"] = tArr;

        nlohmann::json bArr = nlohmann::json::array();
        for (const auto& bd : r.bending) {
            nlohmann::json bj;
            bj["direction"] = bd.direction;
            bj["test_method"] = bd.testMethod;
            if (!bd.specimenWidth.unit.empty()) bj["specimen_width"] = dumpQuantity(bd.specimenWidth);
            if (!bd.specimenLength.unit.empty()) bj["specimen_length"] = dumpQuantity(bd.specimenLength);
            if (!bd.inclineAngle.unit.empty()) bj["incline_angle"] = dumpQuantity(bd.inclineAngle);
            if (!bd.rawOverhangReadings_mm.empty()) bj["raw_overhang_readings_mm"] = bd.rawOverhangReadings_mm;
            bj["overhang_length"] = dumpQuantity(bd.overhangLength);
            bj["bending_length"] = dumpQuantity(bd.bendingLength);
            bj["flexural_rigidity"] = dumpQuantity(bd.flexuralRigidity);
            bArr.push_back(bj);
        }
        j["bending_measurements"] = bArr;
        if (!r.shear.shearRigidity.unit.empty()) {
            j["shear_measurement"] = {{"test_method", r.shear.testMethod}, {"shear_rigidity", dumpQuantity(r.shear.shearRigidity)}};
            if (!r.shear.hysteresis2HG.unit.empty()) j["shear_measurement"]["hysteresis_2HG"] = dumpQuantity(r.shear.hysteresis2HG);
        }
        for (const auto& f : r.friction)
            j["friction_measurements"].push_back({{"against", f.against}, {"test_method", f.testMethod}, {"coefficient", f.coefficient}});

        return j;
    }
};

} // namespace clo3d

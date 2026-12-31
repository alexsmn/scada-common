#pragma once

#include "common/type_system.h"
#include "scada/standard_node_ids.h"
#include "scada/view_service.h"

inline bool WantsBrowseDirection(scada::BrowseDirection direction,
                                 bool forward) {
  if (direction == scada::BrowseDirection::Both)
    return true;

  const bool wants_forward = direction == scada::BrowseDirection::Forward;
  return forward == wants_forward;
}

inline bool WantsReference(const TypeSystem& type_system,
                           const scada::BrowseDescription& description,
                           const scada::NodeId& reference_type_id,
                           bool forward) {
  if (!WantsBrowseDirection(description.direction, forward))
    return false;

  // OPC UA Part 4 §5.9.2.2 Parameters: "If not specified then all References
  // are returned and includeSubtypes is ignored."
  // https://reference.opcfoundation.org/Core/Part4/v105/docs/5.9.2.2
  if (description.reference_type_id.is_null())
    return true;

  if (description.include_subtypes) {
    return type_system.IsSubtypeOf(reference_type_id,
                                   description.reference_type_id);
  } else {
    return reference_type_id == description.reference_type_id;
  }
}

// Whether the browse may want a reference of `supertype_reference_type_id` or
// of any type under it. A node manager asks it before it produces a whole class
// of references; WantsReference then decides about each one.
//
// The requested type may stand on either side: below the class (HasComponent
// for HierarchicalReferences) or, when subtypes are included, above it
// (References).
inline bool WantsReferenceOfSupertype(
    const TypeSystem& type_system,
    const scada::BrowseDescription& description,
    const scada::NodeId& supertype_reference_type_id,
    bool forward) {
  if (!WantsBrowseDirection(description.direction, forward))
    return false;

  // OPC UA Part 4 §5.9.2.2 Parameters: "If not specified then all References
  // are returned and includeSubtypes is ignored."
  // https://reference.opcfoundation.org/Core/Part4/v105/docs/5.9.2.2
  if (description.reference_type_id.is_null())
    return true;

  return type_system.IsSubtypeOf(description.reference_type_id,
                                 supertype_reference_type_id) ||
         (description.include_subtypes &&
          type_system.IsSubtypeOf(supertype_reference_type_id,
                                  description.reference_type_id));
}

inline bool WantsTypeDefinition(const TypeSystem& type_system,
                                const scada::BrowseDescription& description) {
  return WantsReference(type_system, description, scada::id::HasTypeDefinition,
                        true);
}

inline bool WantsOrganizes(const TypeSystem& type_system,
                           const scada::BrowseDescription& description) {
  return WantsReference(type_system, description, scada::id::Organizes, true);
}

inline bool WantsParent(const TypeSystem& type_system,
                        const scada::BrowseDescription& description) {
  return WantsReference(type_system, description,
                        scada::id::HierarchicalReferences, false);
}

// SPDX-FileCopyrightText: 2024 David Andrs <andrsd@gmail.com>
// SPDX-License-Identifier: MIT

#include "krado/extrude.h"
#include "krado/element.h"
#include "krado/mesh.h"
#include "krado/point.h"
#include "krado/vector.h"
#include "krado/log.h"
#include "krado/utils.h"

namespace krado {

namespace {

template <ElementType T>
Element
extrude_element(const Element & /* el */, std::size_t /* layer */, std::size_t /* layer_stride */)
{
    throw Exception("Extrusion of element type '{}' not supported", Element::type(T));
}

template <>
Element
extrude_element<ElementType::LINE2>(const Element & el, std::size_t layer, std::size_t layer_stride)
{
    std::array<Index, Quad4::N_VERTICES> ids;
    ids[0] = el.index(0) + layer * layer_stride;
    ids[1] = el.index(1) + layer * layer_stride;
    ids[2] = el.index(1) + (layer + 1) * layer_stride;
    ids[3] = el.index(0) + (layer + 1) * layer_stride;
    return Element::Quad4(ids);
}

template <>
Element
extrude_element<ElementType::TRI3>(const Element & el, std::size_t layer, std::size_t layer_stride)
{
    std::array<Index, Prism6::N_VERTICES> ids;
    ids[0] = el.index(0) + layer * layer_stride;
    ids[1] = el.index(1) + layer * layer_stride;
    ids[2] = el.index(2) + layer * layer_stride;
    ids[3] = el.index(0) + (layer + 1) * layer_stride;
    ids[4] = el.index(1) + (layer + 1) * layer_stride;
    ids[5] = el.index(2) + (layer + 1) * layer_stride;
    return Element::Prism6(ids);
}

template <>
Element
extrude_element<ElementType::QUAD4>(const Element & el, std::size_t layer, std::size_t layer_stride)
{
    std::array<Index, Hex8::N_VERTICES> ids;
    ids[0] = el.index(0) + layer * layer_stride;
    ids[1] = el.index(1) + layer * layer_stride;
    ids[2] = el.index(2) + layer * layer_stride;
    ids[3] = el.index(3) + layer * layer_stride;
    ids[4] = el.index(0) + (layer + 1) * layer_stride;
    ids[5] = el.index(1) + (layer + 1) * layer_stride;
    ids[6] = el.index(2) + (layer + 1) * layer_stride;
    ids[7] = el.index(3) + (layer + 1) * layer_stride;
    return Element::Hex8(ids);
}

//

template <ElementType T>
int
extrude_element_side(const Element & /* el */, u8 /* side */)
{
    throw Exception("Extrusion of element side for '{}' not supported", Element::type(T));
}

template <>
int
extrude_element_side<ElementType::LINE2>(const Element & /* el */, u8 side)
{
    // this maps edge side to quad side
    std::array<int, 2> quad_side = { 3, 1 };
    return quad_side[side];
}

template <>
int
extrude_element_side<ElementType::TRI3>(const Element & /* el */, u8 side)
{
    // this maps triangle side to prism side
    return side + 1;
}

template <>
int
extrude_element_side<ElementType::QUAD4>(const Element & /* el */, u8 side)
{
    // this maps quad side to hex side
    std::array<int, 4> hex_side = { 0, 3, 1, 2 };
    return hex_side[side];
}

} // namespace

Ptr<Mesh>
extrude(const Mesh & mesh, Vector direction, int layers, double thickness)
{
    Log::info("Extruding mesh: direction={}, layers={}, thickness={}",
              direction,
              layers,
              thickness);

    std::vector<double> thicknesses(layers, thickness / layers);
    return extrude(mesh, direction, thicknesses);
}

Ptr<Mesh>
extrude(const Mesh & mesh, Vector direction, const std::vector<double> & thicknesses)
{
    auto n = direction.normalized();
    auto point_stride = mesh.points().size();
    auto elem_stride = mesh.elements().size();

    // extrude elements
    std::vector<Point> points;
    points.reserve(point_stride * (thicknesses.size() + 1));
    for (const auto & pt : mesh.points())
        points.emplace_back(pt);
    double accumulated_thickness = 0.0;
    for (auto i : make_range(thicknesses.size())) {
        accumulated_thickness += thicknesses[i];
        for (const auto & pt : mesh.points()) {
            auto p = pt + accumulated_thickness * n;
            points.emplace_back(p);
        }
    }
    std::vector<Element> elems;
    auto sz = std::count_if(
        //
        mesh.elements().begin(),
        mesh.elements().end(),
        [](const auto & el) {
            return el.type() == ElementType::LINE2 || el.type() == ElementType::TRI3 ||
                   el.type() == ElementType::QUAD4;
        });
    elems.reserve(thicknesses.size() * sz);
    for (auto i : make_range(thicknesses.size())) {
        for (const auto & el : mesh.elements()) {
            if (el.type() == ElementType::LINE2) {
                elems.emplace_back(extrude_element<ElementType::LINE2>(el, i, point_stride));
            }
            else if (el.type() == ElementType::TRI3) {
                elems.emplace_back(extrude_element<ElementType::TRI3>(el, i, point_stride));
            }
            else if (el.type() == ElementType::QUAD4) {
                elems.emplace_back(extrude_element<ElementType::QUAD4>(el, i, point_stride));
            }
            else
                throw Exception("Extrusion of element type '{}' not supported",
                                Element::type(el.type()));
        }
    }

    auto extruded_mesh = Ptr<Mesh>::alloc(points, elems);
    // extrude cell sets
    for (auto & id : mesh.cell_set_ids()) {
        auto cells = mesh.cell_set(id);
        std::vector<Index> cell_set;
        cell_set.reserve(cells.size() * thicknesses.size());
        for (auto i : make_range(thicknesses.size())) {
            for (const auto & cell : cells)
                cell_set.push_back(cell + (elem_stride * i));
        }
        extruded_mesh->set_cell_set(id, cell_set);
        auto cs_name = mesh.cell_set_name(id);
        if (cs_name.has_value())
            extruded_mesh->set_cell_set_name(id, cs_name.value());
    }

    // extrude side sets
    for (auto id : mesh.side_set_ids()) {
        auto ss = mesh.side_set(id);
        std::vector<SideEntry> extruded_side_set;
        extruded_side_set.reserve(ss.size() * thicknesses.size());
        for (auto i : make_range(thicknesses.size())) {
            for (const auto & entry : ss) {
                auto cell_id = entry.elem + (elem_stride * i);
                const auto & cell = mesh.element(entry.elem);
                if (cell.type() == ElementType::LINE2) {
                    extruded_side_set.emplace_back(
                        cell_id,
                        extrude_element_side<ElementType::LINE2>(cell, entry.side));
                }
                else if (cell.type() == ElementType::TRI3)
                    extruded_side_set.emplace_back(
                        cell_id,
                        extrude_element_side<ElementType::TRI3>(cell, entry.side));
                else if (cell.type() == ElementType::QUAD4)
                    extruded_side_set.emplace_back(
                        cell_id,
                        extrude_element_side<ElementType::QUAD4>(cell, entry.side));
                else
                    throw Exception("Extrusion of element type '{}' not supported in 1D",
                                    Element::type(cell.type()));
            }
        }
        extruded_mesh->set_side_set(id, extruded_side_set);
        auto ss_name = mesh.side_set_name(id);
        if (ss_name.has_value())
            extruded_mesh->set_side_set_name(id, ss_name.value());
    }

    // extrude node sets
    for (auto id : mesh.node_set_ids()) {
        auto ns = mesh.node_set(id);
        std::vector<Index> extruded_node_set;
        extruded_node_set.reserve(ns.size() * thicknesses.size());
        for (auto i : make_range(thicknesses.size())) {
            for (const auto & idx : ns) {
                auto node_id = idx + (point_stride * i);
                extruded_node_set.emplace_back(node_id);
            }
        }
        extruded_mesh->set_node_set(id, extruded_node_set);
        auto ns_name = mesh.node_set_name(id);
        if (ns_name.has_value())
            extruded_mesh->set_node_set_name(id, ns_name.value());
    }

    return extruded_mesh;
}

} // namespace krado

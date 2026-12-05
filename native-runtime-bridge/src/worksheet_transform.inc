/* Original worksheet arrangement, drag and selection actions. */
typedef enum {
    RB_TRANSFORM_FLIP_HORIZONTAL,
    RB_TRANSFORM_FLIP_VERTICAL,
    RB_TRANSFORM_EXPAND,
    RB_TRANSFORM_COMPRESS,
    RB_TRANSFORM_TRANSLATE,
    RB_TRANSFORM_FLIP_SIGNAL_SIDE,
    RB_TRANSFORM_SNAP_TO_GRID,
    RB_TRANSFORM_ALIGN_ROW,
    RB_TRANSFORM_ALIGN_COLUMN,
    RB_TRANSFORM_PICTURE_ORIGINAL_SIZE,
    RB_TRANSFORM_PICTURE_NATURAL_SIZE
} RbWorksheetTransform;

typedef struct {
    const char *kind;
    const char *selector;
    RbWorksheetTransform transform;
} RbWorksheetTransformSpec;

static const RbWorksheetTransformSpec g_worksheet_transforms[] = {
    {"flip_horizontal", "flipHorizontal:", RB_TRANSFORM_FLIP_HORIZONTAL},
    {"flip_vertical", "flipVertical:", RB_TRANSFORM_FLIP_VERTICAL},
    {"expand", "expand:", RB_TRANSFORM_EXPAND},
    {"compress", "compress:", RB_TRANSFORM_COMPRESS},
    {"translate", "moveBy::", RB_TRANSFORM_TRANSLATE},
    {"flip_signal_side", "flipSideOfSelected", RB_TRANSFORM_FLIP_SIGNAL_SIDE},
    {"snap_to_grid", "snapToGrid:", RB_TRANSFORM_SNAP_TO_GRID},
    {"align_row", "alignRow:", RB_TRANSFORM_ALIGN_ROW},
    {"align_column", "alignColumn:", RB_TRANSFORM_ALIGN_COLUMN},
    {"picture_original_size", "setSizeToOriginalSize:", RB_TRANSFORM_PICTURE_ORIGINAL_SIZE},
    {"picture_natural_size", "setSizeToNaturalSize:", RB_TRANSFORM_PICTURE_NATURAL_SIZE},
};

typedef struct {
    Id model;
    OtLoc location;
    RbWorksheetCanvasRect frame;
    OtLoc signal_anchor;
    Id signal_end;
    float angle;
    int id;
    int edge;
    int signal;
    int paired_end_id;
    int attached_signal_id;
    int signal_end_id;
    int signal_side;
} RbWorksheetTransformRow;

typedef struct {
    unsigned count;
    RbWorksheetCanvasRect bounds;
    RbWorksheetTransformRow rows[RB_MAX_BATCH_IDS];
} RbWorksheetTransformSnapshot;

static const RbWorksheetTransformSpec *worksheet_transform_spec(const char *kind)
{
    unsigned i;
    if (kind) {
        for (i = 0; i < _countof(g_worksheet_transforms); ++i)
            if (!strcmp(kind, g_worksheet_transforms[i].kind)) return &g_worksheet_transforms[i];
    }
    return NULL;
}

static int worksheet_transform_read_frame(Id view, RbWorksheetCanvasRect *frame)
{
    ULONG_PTR result = (ULONG_PTR)frame;
    if (!view || (result & 0x80000000u)) return 0;
    ((void (__cdecl *)(ULONG_PTR, Id, Sel))g_objc_send)(result | 0x80000000u, view, SEL("frame"));
    return isfinite(frame->x) && isfinite(frame->y) && isfinite(frame->width) && isfinite(frame->height) &&
           frame->width >= 0.0f && frame->height >= 0.0f;
}

static int worksheet_transform_snapshot(Id canvas, Id selected, int read_frames, int read_signal_side,
                                        RbWorksheetTransformSnapshot *snapshot)
{
    RbWorksheetCanvasRect *bounds = &snapshot->bounds;
    ULONG_PTR address = (ULONG_PTR)bounds;
    unsigned i;
    snapshot->count = UINT0(selected, "count");
    if (snapshot->count > RB_MAX_BATCH_IDS || (address & 0x80000000u)) return 0;
    if (!snapshot->count) return 1;
    /* OpenStep marks the hidden NSRect result pointer. The rectangle argument
     * is the 16-byte value that is replaced with the first member's frame. */
    ((void (__cdecl *)(ULONG_PTR, Id, Sel, RbWorksheetCanvasRect, Id))g_objc_send)(
        address | 0x80000000u, canvas, SEL("getBBox:of:"), *bounds, selected);
    if (!isfinite(bounds->x) || !isfinite(bounds->y) ||
        !isfinite(bounds->width) || !isfinite(bounds->height) ||
        bounds->width < 0.0f || bounds->height < 0.0f) return 0;
    for (i = 0; i < snapshot->count; ++i) {
        RbWorksheetTransformRow *row = &snapshot->rows[i];
        Id paired_end = NULL, attached_signal = NULL;
        Id view = AT(selected, i);
        row->model = SEND0(view, "graphicModel");
        if (read_frames && !worksheet_transform_read_frame(view, &row->frame)) return 0;
        row->id = INT0(row->model, "identification");
        row->edge = CHAR0(row->model, "isEdgeModel") != 0;
        row->signal = CHAR0(row->model, "isSignalModel") != 0;
        if (row->signal && read_signal_side) {
            if (!observe_exact_class(row->model, g_lookup("OTSignalModel")) ||
                !observe_exact_class(view, g_lookup("OTSignalView"))) return 0;
            row->signal_end = SEND0(row->model, "end");
            if (!row->signal_end || !CHAR1(row->signal_end, "isKindOfClass:", g_lookup("OTEndModel"))) return 0;
            row->signal_end_id = INT0(row->signal_end, "identification");
            row->signal_side = INT0(row->model, "locationInfo");
            VOID_LOC_OUT(row->signal_end, "loc:", &row->signal_anchor);
            if (!isfinite(row->signal_anchor.origin.x) || !isfinite(row->signal_anchor.origin.y)) return 0;
        }
        VOID_LOC_OUT(row->model, "loc:", &row->location);
        row->angle = FLOAT0(row->model, "angle");
        if (!isfinite(row->location.origin.x) || !isfinite(row->location.origin.y) ||
            !isfinite(row->angle)) return 0;
        if (CHAR0(row->model, "isEndModel")) {
            paired_end = SEND0(row->model, "related");
            attached_signal = SEND0(row->model, "getSignal");
        }
        row->paired_end_id = paired_end ? INT0(paired_end, "identification") : -1;
        row->attached_signal_id = attached_signal ? INT0(attached_signal, "identification") : -1;
    }
    return 1;
}

static void worksheet_transform_mix(ULONGLONG *stamp, ULONG_PTR item)
{
    *stamp ^= (ULONGLONG)item;
    *stamp *= 1099511628211ULL;
}

static int worksheet_transform_mix_array(ULONGLONG *stamp, Id array)
{
    unsigned i, count = array ? UINT0(array, "count") : 0u;
    if (count > RB_SELECTION_MAX_CANVAS_VIEWS) return 0;
    worksheet_transform_mix(stamp, (ULONG_PTR)array);
    worksheet_transform_mix(stamp, count);
    for (i = 0; i < count; ++i)
        worksheet_transform_mix(stamp, (ULONG_PTR)AT(array, i));
    return 1;
}

/* Keep connection identities and reviewed physical fields independent of
 * display locations and of the native global topology dirty/cache state. */
static int worksheet_transform_topology(Id graphics, Class model_class, ULONGLONG *stamp)
{
    unsigned i, count = UINT0(graphics, "count");
    if (count > RB_SELECTION_MAX_CANVAS_VIEWS) return 0;
    *stamp = 14695981039346656037ULL;
    worksheet_transform_mix(stamp, count);
    for (i = 0; i < count; ++i) {
        Id model = AT(graphics, i);
        worksheet_transform_mix(stamp, (ULONG_PTR)model);
        if (!model) return 0;
        if (!CHAR1(model, "isKindOfClass:", model_class)) continue;
        worksheet_transform_mix(stamp, (ULONG_PTR)INT0(model, "identification"));
        worksheet_transform_mix(stamp, (ULONG_PTR)SEND0(model, "label"));
        if (CHAR0(model, "isEndModel")) {
            worksheet_transform_mix(stamp, (ULONG_PTR)SEND0(model, "related"));
            worksheet_transform_mix(stamp, (ULONG_PTR)SEND0(model, "getFirstEdge"));
            worksheet_transform_mix(stamp, (ULONG_PTR)SEND0(model, "getSecondEdge"));
            worksheet_transform_mix(stamp, (ULONG_PTR)SEND0(model, "element"));
            worksheet_transform_mix(stamp, (ULONG_PTR)SEND0(model, "getSignal"));
            worksheet_transform_mix(stamp, (ULONG_PTR)SEND0(model, "measuringInstrument"));
            worksheet_transform_mix(stamp, (ULONG_PTR)INT0(model, "switchDefaultPosition"));
            worksheet_transform_mix(stamp, observe_float_bits(FLOAT0(model, "switchTime_s")));
            if (!worksheet_transform_mix_array(stamp, SEND0(model, "routeList"))) return 0;
        } else if (CHAR0(model, "isEdgeModel")) {
            Id speeds = SEND0(model, "speedDict");
            worksheet_transform_mix(stamp, (ULONG_PTR)SEND0(model, "end1"));
            worksheet_transform_mix(stamp, (ULONG_PTR)SEND0(model, "end2"));
            worksheet_transform_mix(stamp, (ULONG_PTR)SEND0(model, "element"));
            worksheet_transform_mix(stamp, (ULONG_PTR)SEND0(model, "xLinkTo"));
            worksheet_transform_mix(stamp, (ULONG_PTR)SEND0(model, "xLinkFrom"));
            worksheet_transform_mix(stamp, (ULONG_PTR)INT0(model, "length"));
            worksheet_transform_mix(stamp, observe_float_bits(FLOAT0(model, "gradient")));
            worksheet_transform_mix(stamp, observe_float_bits(FLOAT0(model, "radius")));
            worksheet_transform_mix(stamp, (ULONG_PTR)(CHAR0(model, "equalSpeed") != 0));
            worksheet_transform_mix(stamp, (ULONG_PTR)speeds);
            worksheet_transform_mix(stamp, speeds ? UINT0(speeds, "count") : 0u);
            if (!worksheet_transform_mix_array(stamp, SEND0(model, "speedKeys"))) return 0;
        } else if (CHAR0(model, "isElement")) {
            if (!worksheet_transform_mix_array(stamp, SEND0(model, "ends"))) return 0;
        }
    }
    return 1;
}

static int worksheet_transform_select_plan(RbWorksheetSelectionPlan *plan,
                                           const RbJsonValue *ids, Id seeds)
{
    unsigned i, j;
    if (!ids || ids->type != RB_JSON_ARRAY || !ids->count || ids->count > RB_MAX_BATCH_IDS)
        return 0;
    plan->expected = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", (unsigned)ids->count);
    plan->expected_ids = worksheet_selection_make_set();
    plan->expected_set = worksheet_selection_make_set();
    if (!plan->expected || !plan->expected_ids || !plan->expected_set) return 0;
    for (i = 0; i < ids->count; ++i) {
        Id model, view;
        int id;
        if (!rb_json_as_int(ids->items[i], &id) || id < 0) return 0;
        for (j = 0; j < i; ++j) {
            if (INT0(SEND0(AT(seeds, j), "graphicModel"), "identification") == id) return 0;
        }
        model = find_graphic_by_id(plan->doc, id);
        view = model ? SEND0(model, "graphicView") : NULL;
        if (!view || !worksheet_selection_add(plan, view)) return 0;
        VOID1(seeds, "addObject:", view);
    }
    return worksheet_selection_add_attached(plan) && UINT0(plan->expected, "count") <= RB_MAX_BATCH_IDS;
}

static int worksheet_transform_same_selection(Id before, Id after, int allow_reorder)
{
    unsigned i, count = UINT0(before, "count");
    if (count != UINT0(after, "count")) return 0;
    for (i = 0; i < count; ++i) {
        if (allow_reorder) {
            if (!CHAR1(after, "containsObject:", AT(before, i))) return 0;
        } else if (AT(before, i) != AT(after, i)) {
            return 0;
        }
    }
    return 1;
}

static int worksheet_transform_pairs_selected(Id selected)
{
    unsigned i, count = UINT0(selected, "count");
    for (i = 0; i < count; ++i) {
        Id model = SEND0(AT(selected, i), "graphicModel");
        Id mate, mate_view;
        if (!CHAR0(model, "isEndModel")) continue;
        mate = SEND0(model, "related");
        if (!mate) continue;
        mate_view = SEND0(mate, "graphicView");
        if (!mate_view || !CHAR1(selected, "containsObject:", mate_view)) return 0;
    }
    return 1;
}

static float worksheet_transform_mirror_axis(const RbWorksheetCanvasRect *bounds, int horizontal)
{
    if (horizontal) return (float)(bounds->x + bounds->width / 2.0);
    return (float)(bounds->y + bounds->height / 2.0);
}

static int worksheet_transform_mirror_targets(Id selected, const RbWorksheetTransformSnapshot *before,
                                              int horizontal, OtPoint targets[RB_MAX_BATCH_IDS])
{
    float axis = worksheet_transform_mirror_axis(&before->bounds, horizontal);
    unsigned i;
    if (!isfinite(axis)) return 0;
    for (i = 0; i < before->count; ++i) {
        const RbWorksheetTransformRow *row = &before->rows[i];
        Id view = AT(selected, i);
        float delta;
        targets[i] = row->location.origin;
        /* Edge locations are computed from their Ends. Signals can be moved
         * by the endpoint callback before or after their own selection turn. */
        if (row->edge || row->signal) continue;
        delta = (float)(2.0 * (axis - (double)FLOAT0(view, horizontal ? "centerX" : "centerY")));
        if (CHAR0(row->model, "isEndModel")) {
            if (horizontal && row->location.align.x == 1) {
                delta -= FLOAT0(view, "widthOfGraphicRect");
            } else if (horizontal && row->location.align.x == 2) {
                delta += FLOAT0(view, "widthOfGraphicRect");
            } else if (!horizontal && row->location.align.y == 3) {
                delta -= FLOAT0(view, "heightOfGraphicRect");
            } else if (!horizontal && row->location.align.y == 4) {
                delta += FLOAT0(view, "heightOfGraphicRect");
            }
        }
        if (horizontal) targets[i].x += delta;
        else targets[i].y += delta;
        if (!isfinite(targets[i].x) || !isfinite(targets[i].y)) return 0;
    }
    return 1;
}

static int worksheet_transform_coordinate_matches(float actual, float expected, float original)
{
    double magnitude = fmax(fabs((double)expected), fabs((double)original));
    return fabs((double)actual - expected) <= 0.0005 + magnitude * 8.0 * FLT_EPSILON;
}

static int worksheet_transform_mirror_readback(const RbWorksheetTransformSnapshot *before,
                                               const RbWorksheetTransformSnapshot *after,
                                               RbWorksheetTransform transform,
                                               const OtPoint targets[RB_MAX_BATCH_IDS])
{
    unsigned i;
    for (i = 0; i < before->count; ++i) {
        const RbWorksheetTransformRow *old = &before->rows[i], *now = &after->rows[i];
        OtAlign align = old->location.align;
        if (old->model != now->model ||
            observe_float_bits(old->angle) != observe_float_bits(now->angle)) return 0;
        if (!old->edge && !old->signal &&
            (!worksheet_transform_coordinate_matches(now->location.origin.x, targets[i].x, old->location.origin.x) ||
             !worksheet_transform_coordinate_matches(now->location.origin.y, targets[i].y, old->location.origin.y)))
            return 0;
        if (!CHAR0(old->model, "isEndModel")) continue;
        if (transform == RB_TRANSFORM_FLIP_HORIZONTAL && !align.y && (align.x == 1 || align.x == 2)) {
            align.x = 3 - align.x;
        } else if (transform == RB_TRANSFORM_FLIP_VERTICAL && !align.x && (align.y == 3 || align.y == 4)) {
            align.y = 7 - align.y;
        } else if (!((!align.y && (align.x == 1 || align.x == 2)) ||
                     (!align.x && (align.y == 3 || align.y == 4)))) {
            /* Other native alignment codes are observed without imposing a
             * prediction for the paired 90-degree callbacks. */
            continue;
        }
        if (align.x != now->location.align.x || align.y != now->location.align.y) return 0;
    }
    return 1;
}

static int worksheet_transform_scale_readback(const RbWorksheetTransformSnapshot *before,
                                              const RbWorksheetTransformSnapshot *after, double factor)
{
    double min_x = before->bounds.x + (double)before->bounds.width;
    double min_y = before->bounds.y + (double)before->bounds.height;
    unsigned i;
    for (i = 0; i < before->count; ++i) {
        min_x = fmin(min_x, before->rows[i].location.origin.x);
        min_y = fmin(min_y, before->rows[i].location.origin.y);
    }
    for (i = 0; i < before->count; ++i) {
        const RbWorksheetTransformRow *old = &before->rows[i], *now = &after->rows[i];
        float x, y;
        if (old->model != now->model) return 0;
        if (old->edge) continue;
        x = (float)(min_x + (old->location.origin.x - min_x) * factor);
        y = (float)(min_y + (old->location.origin.y - min_y) * factor);
        if (!isfinite(x) || !isfinite(y) ||
            !worksheet_transform_coordinate_matches(now->location.origin.x, x, old->location.origin.x) ||
            !worksheet_transform_coordinate_matches(now->location.origin.y, y, old->location.origin.y) ||
            old->location.align.x != now->location.align.x || old->location.align.y != now->location.align.y)
            return 0;
    }
    return 1;
}

static int worksheet_transform_drag_point(const RbJsonValue *input, OtPoint *point)
{
    double x, y;
    if (!input || input->type != RB_JSON_ARRAY || input->count != 2u ||
        !rb_json_as_double(input->items[0], &x) || !rb_json_as_double(input->items[1], &y) ||
        !isfinite(x) || !isfinite(y) || fabs(x) > 10000000.0 || fabs(y) > 10000000.0) return 0;
    point->x = (float)x;
    point->y = (float)y;
    return 1;
}

static int worksheet_transform_selected_model(Id selected_set, Id model)
{
    Id view = model ? SEND0(model, "graphicView") : NULL;
    return view && CHAR1(selected_set, "containsObject:", view);
}

static int worksheet_transform_end_attachments_selected(Id selected_set, Id model)
{
    const char *selectors[] = {"getFirstEdge", "getSecondEdge", "getSignal", "measuringInstrument"};
    unsigned i;
    for (i = 0; i < _countof(selectors); ++i) {
        Id attached = SEND0(model, selectors[i]);
        if (attached && !worksheet_transform_selected_model(selected_set, attached)) return 0;
    }
    return 1;
}

static Id worksheet_transform_view_set(Id selected)
{
    Id set = worksheet_selection_make_set();
    unsigned i;
    if (!set) return NULL;
    for (i = 0; i < UINT0(selected, "count"); ++i) VOID1(set, "addObject:", AT(selected, i));
    return set;
}

static void worksheet_transform_other_locations(Id graphics, Id selected_set, ULONGLONG *stamp)
{
    unsigned i, count = UINT0(graphics, "count");
    Class model_class = g_lookup("OTGraphicModel"), signal_class = g_lookup("OTSignalModel");
    *stamp = 14695981039346656037ULL;
    for (i = 0; i < count; ++i) {
        Id model = AT(graphics, i), view;
        OtLoc location = {0};
        if (!CHAR1(model, "isKindOfClass:", model_class)) continue;
        view = SEND0(model, "graphicView");
        if (!view || CHAR1(selected_set, "containsObject:", view)) continue;
        VOID_LOC_OUT(model, "loc:", &location);
        worksheet_transform_mix(stamp, (ULONG_PTR)model);
        worksheet_transform_mix(stamp, observe_float_bits(location.origin.x));
        worksheet_transform_mix(stamp, observe_float_bits(location.origin.y));
        worksheet_transform_mix(stamp, location.align.x);
        worksheet_transform_mix(stamp, location.align.y);
        worksheet_transform_mix(stamp, observe_float_bits(FLOAT0(model, "angle")));
        if (observe_exact_class(model, signal_class)) {
            worksheet_transform_mix(stamp, (ULONG_PTR)INT0(model, "locationInfo"));
        }
    }
}

static int worksheet_transform_translate_targets(Id selected, Id selected_set,
                                                  const RbWorksheetTransformSnapshot *before, OtPoint delta,
                                                  OtPoint targets[RB_MAX_BATCH_IDS])
{
    Class base_class = g_lookup("OTGraphicView"), edge_class = g_lookup("OTEdgeView");
    Class plot_class = g_lookup("OTPlotView");
    Method *base_move = g_get_method(base_class, SEL("moveBy::"));
    Method *edge_move = g_get_method(edge_class, SEL("moveBy::"));
    Method *plot_move = g_get_method(plot_class, SEL("moveBy::"));
    Method *base_end = g_get_method(base_class, SEL("endMove"));
    unsigned i;
    int changed = 0;
    if (!base_move || !edge_move || !plot_move || !base_end) return 0;

    for (i = 0; i < before->count; ++i) {
        const RbWorksheetTransformRow *row = &before->rows[i];
        Id view = AT(selected, i), model = row->model;
        Class view_class;
        Method *move, *end;
        float weight = 1.0f;
        memcpy(&view_class, view, sizeof(view_class));
        if (!view_class) return 0;
        move = g_get_method(view_class, SEL("moveBy::"));
        end = g_get_method(view_class, SEL("endMove"));
        if (!move || !end || end->imp != base_end->imp) return 0;
        if (row->edge) {
            if (view_class != edge_class || move->imp != edge_move->imp) return 0;
            weight = 0.5f * (float)(
                worksheet_transform_selected_model(selected_set, SEND0(model, "end1")) +
                worksheet_transform_selected_model(selected_set, SEND0(model, "end2")));
        } else {
            Imp expected = view_class == plot_class ? plot_move->imp : base_move->imp;
            if (move->imp != expected) return 0;
            if (CHAR0(model, "isEndModel")) {
                /* Normal selection already includes these views. Filtered
                 * partial selections are rejected before any native move. */
                if (!worksheet_transform_end_attachments_selected(selected_set, model)) return 0;
            } else if (row->signal && !worksheet_transform_selected_model(selected_set, SEND0(model, "end"))) {
                /* A portable translation retains each signal at its native
                 * anchor. A signal-only move may save a displaced glyph. */
                return 0;
            }
        }
        targets[i].x = row->location.origin.x + delta.x * weight;
        targets[i].y = row->location.origin.y + delta.y * weight;
        if (!isfinite(targets[i].x) || !isfinite(targets[i].y) ||
            (!row->edge && (!isfinite(row->frame.x + delta.x) || !isfinite(row->frame.y + delta.y))))
            return 0;
        if (!row->edge &&
            (targets[i].x != row->location.origin.x || targets[i].y != row->location.origin.y)) changed = 1;
    }
    return changed;
}

static void worksheet_transform_translate(Id doc, Id canvas, Id selected,
                                          const RbWorksheetTransformSnapshot *before, OtPoint delta)
{
    unsigned i;
    int edge_pass;
    for (i = 0; i < before->count; ++i) {
        ((void (__cdecl *)(Id, Sel, RbWorksheetCanvasRect))g_objc_send)(
            canvas, SEL("invalidateRect:"), before->rows[i].frame);
    }
    /* The original drag moves graphics and recalculates attached Edge
     * views. A final Edge pass uses both final endpoints even when the
     * native selection order places an Edge before a moving endpoint. */
    for (edge_pass = 0; edge_pass <= 1; ++edge_pass) {
        for (i = 0; i < before->count; ++i) {
            if (before->rows[i].edge != edge_pass) continue;
            ((void (__cdecl *)(Id, Sel, float, float))g_objc_send)(
                AT(selected, i), SEL("moveBy::"), delta.x, delta.y);
        }
    }
    for (i = 0; i < before->count; ++i) {
        VOID0(AT(selected, i), "endMove");
        VOID0(AT(selected, i), "invalidateFrame");
    }
    VOID0(canvas, "validateRect");
    /* Explicit publication marks the original document dirty even where
     * the stock drag views only update their model location. */
    VOID0(doc, "dirty");
}

static int worksheet_transform_translate_readback(const RbWorksheetTransformSnapshot *before,
                                                  const RbWorksheetTransformSnapshot *after,
                                                  const OtPoint targets[RB_MAX_BATCH_IDS], OtPoint delta)
{
    unsigned i;
    for (i = 0; i < before->count; ++i) {
        const RbWorksheetTransformRow *old = &before->rows[i], *now = &after->rows[i];
        if (old->model != now->model || observe_float_bits(old->angle) != observe_float_bits(now->angle) ||
            old->location.align.x != now->location.align.x || old->location.align.y != now->location.align.y ||
            !worksheet_transform_coordinate_matches(now->location.origin.x, targets[i].x, old->location.origin.x) ||
            !worksheet_transform_coordinate_matches(now->location.origin.y, targets[i].y, old->location.origin.y))
            return 0;
        if (!old->edge &&
            (!worksheet_transform_coordinate_matches(now->frame.x, old->frame.x + delta.x, old->frame.x) ||
             !worksheet_transform_coordinate_matches(now->frame.y, old->frame.y + delta.y, old->frame.y) ||
             now->frame.width != old->frame.width || now->frame.height != old->frame.height))
            return 0;
    }
    return 1;
}

static int worksheet_transform_alignment_targets(Id doc, Id canvas, Id selected_set,
                                                 const RbWorksheetTransformSnapshot *before,
                                                 RbWorksheetTransform transform, OtPoint targets[RB_MAX_BATCH_IDS])
{
    OtPoint anchor = before->rows[0].location.origin;
    unsigned i;
    if (transform == RB_TRANSFORM_SNAP_TO_GRID) {
        RbWorksheetGrid grid;
        if (!worksheet_read_grid(doc, &grid) || grid.x <= 0 || grid.y <= 0) return 0;
    }
    for (i = 0; i < before->count; ++i) {
        const RbWorksheetTransformRow *row = &before->rows[i];
        OtPoint origin = row->location.origin;
        OtPoint target = origin;
        if (transform == RB_TRANSFORM_SNAP_TO_GRID) VOID1(canvas, "grid:", &target);
        else if (transform == RB_TRANSFORM_ALIGN_ROW) target.y = anchor.y;
        else target.x = anchor.x;
        if (!isfinite(target.x - origin.x) || !isfinite(target.y - origin.y)) return 0;
        if ((target.x != origin.x || target.y != origin.y) && CHAR0(row->model, "isEndModel") &&
            !worksheet_transform_end_attachments_selected(selected_set, row->model)) return 0;
        targets[i] = target;
    }
    return 1;
}

static int worksheet_transform_alignment_readback(const RbWorksheetTransformSnapshot *before,
                                                  const RbWorksheetTransformSnapshot *after,
                                                  const OtPoint targets[RB_MAX_BATCH_IDS])
{
    unsigned i;
    for (i = 0; i < before->count; ++i) {
        const RbWorksheetTransformRow *old = &before->rows[i], *now = &after->rows[i];
        if (old->model != now->model || observe_float_bits(old->angle) != observe_float_bits(now->angle) ||
            old->location.align.x != now->location.align.x || old->location.align.y != now->location.align.y)
            return 0;
        /* Edge views redraw from their endpoints instead of moving independently. */
        if (!old->edge &&
            (!worksheet_transform_coordinate_matches(now->location.origin.x, targets[i].x, old->location.origin.x) ||
             !worksheet_transform_coordinate_matches(now->location.origin.y, targets[i].y, old->location.origin.y)))
            return 0;
    }
    return 1;
}

typedef struct {
    Id image;
    OtPoint original_size;
    RbWorksheetCanvasRect target;
} RbWorksheetPictureSize;

static int worksheet_picture_target(RbWorksheetTransform transform, const RbWorksheetTransformRow *row,
                                    OtPoint original_size, RbWorksheetCanvasRect *target)
{
    int rotated;
    if (!isfinite(row->angle) || !isfinite(original_size.x) || !isfinite(original_size.y) ||
        original_size.x <= 0.0f || original_size.y <= 0.0f) return 0;
    *target = row->frame;
    rotated = fmod(row->angle, 180.0) != 0.0;
    if (transform == RB_TRANSFORM_PICTURE_ORIGINAL_SIZE) {
        target->width = rotated ? original_size.y : original_size.x;
        target->height = rotated ? original_size.x : original_size.y;
    } else {
        float ratio = original_size.y / original_size.x;
        if (rotated) target->width = ratio * target->height;
        else target->height = ratio * target->width;
    }
    return isfinite(target->width) && target->width > 0.0f &&
           isfinite(target->height) && target->height > 0.0f;
}

static int worksheet_picture_size_plan(Id canvas, Id selection, const RbWorksheetTransformSnapshot *snapshot,
                                       RbWorksheetTransform transform, RbWorksheetPictureSize *picture)
{
    Class image_rep = g_lookup("NSImageRep");
    Id view, model;
    if (snapshot->count != 1u || !image_rep) return 0;
    view = AT(selection, 0u);
    model = snapshot->rows[0].model;
    if (!observe_exact_class(view, g_lookup("OTLogoView")) || !observe_exact_class(model, g_lookup("OTLogoModel")) ||
        SEND0(view, "superview") != canvas || SEND0(model, "graphicView") != view) return 0;
    picture->image = SEND0(view, "image");
    if (!picture->image || !CHAR1(picture->image, "isKindOfClass:", image_rep)) return 0;
    picture->original_size.x = FLOAT0(model, "originalWidth");
    picture->original_size.y = FLOAT0(model, "originalHeight");
    return worksheet_picture_target(transform, &snapshot->rows[0], picture->original_size, &picture->target);
}

static int worksheet_picture_size_readback(Id view, const RbWorksheetTransformRow *old,
                                           const RbWorksheetTransformRow *now, const RbWorksheetPictureSize *size)
{
    return old->model == now->model && SEND0(view, "image") == size->image &&
           FLOAT0(now->model, "originalWidth") == size->original_size.x &&
           FLOAT0(now->model, "originalHeight") == size->original_size.y &&
           observe_float_bits(old->angle) == observe_float_bits(now->angle) &&
           old->location.align.x == now->location.align.x && old->location.align.y == now->location.align.y &&
           now->frame.x == size->target.x && now->frame.y == size->target.y &&
           worksheet_transform_coordinate_matches(now->frame.width, size->target.width, old->frame.width) &&
           worksheet_transform_coordinate_matches(now->frame.height, size->target.height, old->frame.height);
}

static int worksheet_transform_display_bank(Id owner, ULONGLONG *stamp)
{
    Id bank = SEND0(owner, "sigIndList");
    unsigned i, count = bank ? UINT0(bank, "count") : 0u;
    if (count > RB_SELECTION_MAX_CANVAS_VIEWS) return 0;
    worksheet_transform_mix(stamp, (ULONG_PTR)bank);
    worksheet_transform_mix(stamp, count);
    for (i = 0; i < count; ++i) {
        Id entry = AT(bank, i);
        if (!observe_exact_class(entry, g_lookup("OTSigInd"))) return 0;
        worksheet_transform_mix(stamp, (ULONG_PTR)entry);
        worksheet_transform_mix(stamp, (ULONG_PTR)SEND0(entry, "routeOrEnd"));
        worksheet_transform_mix(stamp, (ULONG_PTR)INT0(entry, "indication"));
    }
    return 1;
}

static int worksheet_transform_signal_displays(Id graphics, ULONGLONG *stamp)
{
    Class end_class = g_lookup("OTEndModel"), signal_class = g_lookup("OTSignalModel");
    Class route_class = g_lookup("OTRoute");
    unsigned i, j;
    *stamp = 14695981039346656037ULL;
    for (i = 0; i < UINT0(graphics, "count"); ++i) {
        Id model = AT(graphics, i);
        if (observe_exact_class(model, signal_class)) {
            worksheet_transform_mix(stamp, (ULONG_PTR)model);
            worksheet_transform_mix(stamp, (ULONG_PTR)SEND0(model, "end"));
            worksheet_transform_mix(stamp, (ULONG_PTR)INT0(model, "signalType"));
            worksheet_transform_mix(stamp, (ULONG_PTR)INT0(model, "signalShowType"));
            if (!worksheet_transform_display_bank(model, stamp)) return 0;
        } else if (CHAR1(model, "isKindOfClass:", end_class)) {
            Id routes = SEND0(model, "routeList");
            unsigned route_count = routes ? UINT0(routes, "count") : 0u;
            if (route_count > RB_SELECTION_MAX_CANVAS_VIEWS) return 0;
            for (j = 0; j < route_count; ++j) {
                Id route = AT(routes, j);
                if (!observe_exact_class(route, route_class)) return 0;
                worksheet_transform_mix(stamp, (ULONG_PTR)route);
                worksheet_transform_mix(stamp, (ULONG_PTR)SEND0(route, "startSignal"));
                worksheet_transform_mix(stamp, (ULONG_PTR)SEND0(route, "endSignal"));
                if (!worksheet_transform_display_bank(route, stamp)) return 0;
            }
        }
    }
    return 1;
}

static int worksheet_transform_flip_signal_targets(Id doc, const RbWorksheetTransformSnapshot *before)
{
    unsigned i;
    for (i = 0; i < before->count; ++i) {
        const RbWorksheetTransformRow *row = &before->rows[i];
        if (!row->signal || (row->signal_side != 0 && row->signal_side != 1) ||
            row->signal_end_id < 0 || SEND0(row->signal_end, "getSignal") != row->model ||
            find_end_by_id(doc, row->signal_end_id) != row->signal_end) return 0;
    }
    return 1;
}

static int worksheet_transform_same_location(const OtLoc *left, const OtLoc *right)
{
    return observe_float_bits(left->origin.x) == observe_float_bits(right->origin.x) &&
           observe_float_bits(left->origin.y) == observe_float_bits(right->origin.y) &&
           left->align.x == right->align.x && left->align.y == right->align.y;
}

static int worksheet_transform_flip_signal_readback(const RbWorksheetTransformSnapshot *before,
                                                    const RbWorksheetTransformSnapshot *after)
{
    unsigned i;
    for (i = 0; i < before->count; ++i) {
        const RbWorksheetTransformRow *old = &before->rows[i], *now = &after->rows[i];
        if (old->model != now->model || old->signal_end != now->signal_end ||
            old->signal_end_id != now->signal_end_id || now->signal_side != 1 - old->signal_side ||
            observe_float_bits(old->angle) != observe_float_bits(now->angle) ||
            !worksheet_transform_same_location(&old->signal_anchor, &now->signal_anchor) ||
            !worksheet_transform_same_location(&now->location, &now->signal_anchor))
            return 0;
    }
    return 1;
}

static void worksheet_transform_write_point(RbJsonBuf *out, OtPoint point)
{
    rb_jbuf_char(out, '[');
    rb_jbuf_double(out, point.x); rb_jbuf_char(out, ',');
    rb_jbuf_double(out, point.y); rb_jbuf_char(out, ']');
}

static const char *worksheet_transform_branch(Id canvas, unsigned count,
                                               const RbWorksheetTransformSpec *spec)
{
    if (!count) return "empty_selection";
    if (spec->transform == RB_TRANSFORM_COMPRESS) return "scale_by_half";
    if (spec->transform != RB_TRANSFORM_EXPAND) return spec->kind;
    if (!CHAR0(canvas, "allSelectedVerticesHaveSameLocation")) return "scale_by_two";
    if (INT0(canvas, "numberOfSelectedEdges") != 0) return "expand_along_edges";
    return "expand_along_ends";
}

static void worksheet_transform_write_snapshot(RbJsonBuf *out, const RbWorksheetTransformSnapshot *snapshot,
                                               int include_frames, int include_signal_side)
{
    const RbWorksheetCanvasRect *bounds = &snapshot->bounds;
    unsigned i;
    rb_jbuf_char(out, '{');
    rb_jbuf_key(out, "bounds", 0);
    if (snapshot->count) {
        rb_jbuf_char(out, '[');
        rb_jbuf_double(out, bounds->x); rb_jbuf_char(out, ',');
        rb_jbuf_double(out, bounds->y); rb_jbuf_char(out, ',');
        rb_jbuf_double(out, bounds->width); rb_jbuf_char(out, ',');
        rb_jbuf_double(out, bounds->height); rb_jbuf_char(out, ']');
    } else {
        rb_jbuf_null(out);
    }
    rb_jbuf_key(out, "graphics", 1); rb_jbuf_char(out, '[');
    for (i = 0; i < snapshot->count; ++i) {
        const RbWorksheetTransformRow *row = &snapshot->rows[i];
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "graphic_id", 0); rb_jbuf_int(out, row->id);
        rb_jbuf_key(out, "x", 1); rb_jbuf_double(out, row->location.origin.x);
        rb_jbuf_key(out, "y", 1); rb_jbuf_double(out, row->location.origin.y);
        rb_jbuf_key(out, "align_x", 1); rb_jbuf_int(out, row->location.align.x);
        rb_jbuf_key(out, "align_y", 1); rb_jbuf_int(out, row->location.align.y);
        rb_jbuf_key(out, "angle", 1); rb_jbuf_double(out, row->angle);
        if (include_frames) {
            rb_jbuf_key(out, "frame", 1); rb_jbuf_char(out, '[');
            rb_jbuf_double(out, row->frame.x); rb_jbuf_char(out, ',');
            rb_jbuf_double(out, row->frame.y); rb_jbuf_char(out, ',');
            rb_jbuf_double(out, row->frame.width); rb_jbuf_char(out, ',');
            rb_jbuf_double(out, row->frame.height); rb_jbuf_char(out, ']');
        }
        rb_jbuf_key(out, "edge_redraw_only", 1); rb_jbuf_bool(out, row->edge);
        if (include_signal_side && row->signal) {
            rb_jbuf_key(out, "signal_end_id", 1); rb_jbuf_int(out, row->signal_end_id);
            rb_jbuf_key(out, "signal_side", 1); rb_jbuf_int(out, row->signal_side);
            rb_jbuf_key(out, "signal_anchor_xy", 1); worksheet_transform_write_point(out, row->signal_anchor.origin);
        }
        rb_jbuf_key(out, "paired_end_id", 1);
        if (row->paired_end_id >= 0) rb_jbuf_int(out, row->paired_end_id); else rb_jbuf_null(out);
        rb_jbuf_key(out, "attached_signal_id", 1);
        if (row->attached_signal_id >= 0) rb_jbuf_int(out, row->attached_signal_id); else rb_jbuf_null(out);
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']'); rb_jbuf_char(out, '}');
}

static void handle_worksheet_kilometration(RbExecCtx *ctx);

static void handle_worksheet_transform(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *kind = rb_json_as_string(rb_json_get(ctx->params, "kind"));
    const RbWorksheetTransformSpec *spec = worksheet_transform_spec(kind);
    const RbJsonValue *expected = rb_json_get(ctx->params, "expected_selected_graphic_ids");
    const RbJsonValue *ids = rb_json_get(ctx->params, "graphic_ids");
    const RbJsonValue *from_arg = rb_json_get(ctx->params, "drag_from_xy");
    const RbJsonValue *to_arg = rb_json_get(ctx->params, "drag_to_xy");
    RbWorksheetSelectionPlan plan = {0};
    RbWorksheetTransformSnapshot before_state = {0}, after_state = {0};
    RbWorksheetPictureSize picture_size = {0};
    OtPoint targets[RB_MAX_BATCH_IDS], from = {0}, to = {0}, delta = {0};
    RbDocSlot *slot;
    Id app, graphics, before, after, seeds = NULL, selected_set = NULL;
    ULONGLONG topology_before, topology_after, locations_before = 0, locations_after;
    ULONGLONG displays_before = 0, displays_after;
    int apply, select_requested, mirror, translate, flip_signal_side, align, picture, spatial_details;
    int picture_ready = 0, picture_changed = 0;
    int dirty, dirty_after, topology_dirty, topology_dirty_after;
    const char *branch;
    char code[64], message[160];
    unsigned i, view_count;

    if (kind && !strcmp(kind, "calculate_kilometre_points")) {
        handle_worksheet_kilometration(ctx);
        return;
    }
    if (!ctx->params || !spec || !action) goto invalid;
    apply = !strcmp(action, "apply");
    select_requested = !strcmp(action, "select");
    translate = spec->transform == RB_TRANSFORM_TRANSLATE;
    flip_signal_side = spec->transform == RB_TRANSFORM_FLIP_SIGNAL_SIDE;
    align = spec->transform >= RB_TRANSFORM_SNAP_TO_GRID && spec->transform <= RB_TRANSFORM_ALIGN_COLUMN;
    picture = spec->transform >= RB_TRANSFORM_PICTURE_ORIGINAL_SIZE;
    spatial_details = translate || flip_signal_side || align || picture;
    if ((!apply && !select_requested && strcmp(action, "inspect")) ||
        (select_requested != (ids != NULL)) || (apply && !expected) || (select_requested && expected) ||
        (from_arg != NULL) != (to_arg != NULL) || (from_arg && (!translate || select_requested)) ||
        (apply && translate && !from_arg) ||
        (from_arg && (!worksheet_transform_drag_point(from_arg, &from) ||
                      !worksheet_transform_drag_point(to_arg, &to))) ||
        ctx->params->count != 3u + (expected != NULL) + (ids != NULL) + (from_arg ? 2u : 0u)) goto invalid;
    slot = resolve_live_doc(ctx->params, code, sizeof(code), message, sizeof(message));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, message);
        return;
    }
    app = get_controller();
    plan.doc = (Id)slot->doc_ptr;
    plan.canvas = SEND0(plan.doc, "documentView");
    graphics = SEND0(plan.doc, "graphicArray");
    if (!app || !graphics || !observe_exact_class(plan.canvas, g_lookup("OTDocView")) ||
        SEND0(app, "currentDocument") != plan.doc || SEND0(app, "currentDocView") != plan.canvas)
        goto unsupported;

    plan.views = SEND0(plan.canvas, "graphicViews");
    plan.view_class = g_lookup("OTGraphicView");
    plan.model_class = g_lookup("OTGraphicModel");
    if (!plan.views || !plan.view_class || !plan.model_class ||
        (view_count = UINT0(plan.views, "count")) > RB_SELECTION_MAX_CANVAS_VIEWS) goto unsupported;
    before = worksheet_selection_snapshot(&plan);
    if (!before || !worksheet_transform_snapshot(plan.canvas, before, spatial_details, flip_signal_side, &before_state) ||
        !worksheet_transform_topology(graphics, plan.model_class, &topology_before)) goto unsupported;
    if (!worksheet_selection_matches_input(before, expected)) {
        write_error_json(&ctx->response, ctx->id_val, "ORIGINAL_SELECTION_CHANGED",
                         "The original ordered worksheet selection changed");
        return;
    }

    mirror = spec->transform <= RB_TRANSFORM_FLIP_VERTICAL;
    branch = worksheet_transform_branch(plan.canvas, before_state.count, spec);
    if (apply && !picture && (!before_state.count || !worksheet_transform_pairs_selected(before))) goto invalid;
    if (picture && !select_requested) {
        picture_ready = worksheet_picture_size_plan(plan.canvas, before, &before_state, spec->transform, &picture_size);
        if (apply && !picture_ready) goto picture_unavailable;
    }
    if (from_arg) {
        VOID1(plan.canvas, "grid:", &from);
        VOID1(plan.canvas, "grid:", &to);
        delta.x = to.x - from.x;
        delta.y = to.y - from.y;
        if (!isfinite(delta.x) || !isfinite(delta.y)) goto unsupported;
    }
    if (apply && spatial_details) {
        selected_set = worksheet_transform_view_set(before);
        if (!selected_set) goto unsupported;
        worksheet_transform_other_locations(graphics, selected_set, &locations_before);
        if (translate && !worksheet_transform_translate_targets(before, selected_set, &before_state, delta, targets))
            goto translation_unavailable;
        if (flip_signal_side &&
            (!worksheet_transform_flip_signal_targets(plan.doc, &before_state) ||
             !worksheet_transform_signal_displays(graphics, &displays_before))) goto signal_side_unavailable;
        if (align && !worksheet_transform_alignment_targets(plan.doc, plan.canvas, selected_set, &before_state,
                                                            spec->transform, targets))
            goto alignment_unavailable;
    }
    if (apply && mirror && !worksheet_transform_mirror_targets(
        before, &before_state, spec->transform == RB_TRANSFORM_FLIP_HORIZONTAL, targets))
        goto unsupported;
    if (select_requested) {
        seeds = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", 16u);
        if (!seeds || !worksheet_transform_select_plan(&plan, ids, seeds)) goto invalid;
    }
    dirty = CHAR0(plan.doc, "isDirty") != 0;
    topology_dirty = CHAR0(plan.doc, "isDirtyTopo") != 0;
    if (apply) {
        if (translate) worksheet_transform_translate(plan.doc, plan.canvas, before, &before_state, delta);
        else if (flip_signal_side) VOID0(plan.canvas, spec->selector);
        else if (picture) {
            Id view = AT(before, 0u);
            /* The native context menu supplies the view itself as sender. */
            VOID1(view, spec->selector, view);
        } else VOID1(mirror || align ? plan.canvas : app, spec->selector, NULL);
    } else if (select_requested) {
        VOID0(plan.canvas, "deselectAll");
        for (i = 0; i < UINT0(seeds, "count"); ++i) VOID0(AT(seeds, i), "select");
        for (i = 0; i < UINT0(plan.expected, "count"); ++i) VOID0(AT(plan.expected, i), "invalidateFrame");
    }

    if (!doc_is_live(plan.doc) || SEND0(app, "currentDocument") != plan.doc ||
        SEND0(app, "currentDocView") != plan.canvas || SEND0(plan.canvas, "graphicViews") != plan.views ||
        UINT0(plan.views, "count") != view_count || SEND0(plan.doc, "graphicArray") != graphics ||
        !worksheet_transform_topology(graphics, plan.model_class, &topology_after) ||
        topology_before != topology_after) goto mismatch;
    after = worksheet_selection_snapshot(&plan);
    if (!after || !worksheet_transform_snapshot(plan.canvas, after, spatial_details, flip_signal_side, &after_state)) goto mismatch;
    if (select_requested) {
        if (!worksheet_selection_verify(&plan, after)) goto mismatch;
        branch = worksheet_transform_branch(plan.canvas, after_state.count, spec);
        if (picture) picture_ready = worksheet_picture_size_plan(plan.canvas, after, &after_state,
                                                                spec->transform, &picture_size);
    } else {
        int reordered = apply && (!strcmp(branch, "expand_along_edges") || !strcmp(branch, "expand_along_ends"));
        if (!worksheet_transform_same_selection(before, after, reordered)) goto mismatch;
        if (apply && mirror && !worksheet_transform_mirror_readback(
            &before_state, &after_state, spec->transform, targets)) goto mismatch;
        if (apply && spatial_details) {
            worksheet_transform_other_locations(graphics, selected_set, &locations_after);
            if (locations_after != locations_before) goto mismatch;
        }
        if (apply && translate &&
            !worksheet_transform_translate_readback(&before_state, &after_state, targets, delta)) goto mismatch;
        if (apply && align && !worksheet_transform_alignment_readback(&before_state, &after_state, targets))
            goto mismatch;
        if (apply && picture) {
            const RbWorksheetTransformRow *old = &before_state.rows[0], *now = &after_state.rows[0];
            if (!worksheet_picture_size_readback(AT(after, 0u), old, now, &picture_size)) goto mismatch;
            picture_changed = old->frame.width != now->frame.width || old->frame.height != now->frame.height;
            if (picture_changed) VOID0(plan.doc, "dirty");
            VOID0(app, "updateInspector");
        }
        if (apply && flip_signal_side &&
            (!worksheet_transform_flip_signal_readback(&before_state, &after_state) ||
             !worksheet_transform_signal_displays(graphics, &displays_after) || displays_after != displays_before))
            goto mismatch;
        if (apply && !spatial_details && !mirror && !reordered && !worksheet_transform_scale_readback(
            &before_state, &after_state, spec->transform == RB_TRANSFORM_COMPRESS ? 0.5 : 2.0))
            goto mismatch;
    }
    dirty_after = CHAR0(plan.doc, "isDirty") != 0;
    topology_dirty_after = CHAR0(plan.doc, "isDirtyTopo") != 0;
    if (apply ? ((!picture || picture_changed || dirty) && !dirty_after)
              : (dirty != dirty_after || topology_dirty != topology_dirty_after))
        goto mismatch;

    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "doc_handle", 0); rb_jbuf_uint(&ctx->response, slot->handle_id);
    rb_jbuf_key(&ctx->response, "doc_epoch", 1); rb_jbuf_uint(&ctx->response, slot->doc_epoch);
    rb_jbuf_key(&ctx->response, "action", 1); rb_jbuf_str(&ctx->response, action);
    rb_jbuf_key(&ctx->response, "kind", 1); rb_jbuf_str(&ctx->response, spec->kind);
    rb_jbuf_key(&ctx->response, "original_selector", 1); rb_jbuf_str(&ctx->response, spec->selector);
    rb_jbuf_key(&ctx->response, "original_action_called", 1); rb_jbuf_bool(&ctx->response, apply);
    rb_jbuf_key(&ctx->response, "branch", 1); rb_jbuf_str(&ctx->response, branch);
    if (mirror && (select_requested ? after_state.count : before_state.count)) {
        rb_jbuf_key(&ctx->response, "mirror_axis_coordinate", 1);
        rb_jbuf_double(&ctx->response, worksheet_transform_mirror_axis(
            select_requested ? &after_state.bounds : &before_state.bounds,
            spec->transform == RB_TRANSFORM_FLIP_HORIZONTAL));
    }
    if (from_arg) {
        rb_jbuf_key(&ctx->response, "snapped_drag_from_xy", 1); worksheet_transform_write_point(&ctx->response, from);
        rb_jbuf_key(&ctx->response, "snapped_drag_to_xy", 1); worksheet_transform_write_point(&ctx->response, to);
        rb_jbuf_key(&ctx->response, "effective_delta_xy", 1); worksheet_transform_write_point(&ctx->response, delta);
    }
    if (spec->transform == RB_TRANSFORM_ALIGN_ROW || spec->transform == RB_TRANSFORM_ALIGN_COLUMN) {
        const RbWorksheetTransformSnapshot *anchor_state = select_requested ? &after_state : &before_state;
        if (anchor_state->count) {
            const RbWorksheetTransformRow *anchor = &anchor_state->rows[0];
            rb_jbuf_key(&ctx->response, "anchor_graphic_id", 1); rb_jbuf_int(&ctx->response, anchor->id);
            rb_jbuf_key(&ctx->response, "anchor_coordinate", 1);
            rb_jbuf_double(&ctx->response, spec->transform == RB_TRANSFORM_ALIGN_ROW
                ? anchor->location.origin.y : anchor->location.origin.x);
        }
    }
    if (picture) {
        rb_jbuf_key(&ctx->response, "picture_size_available", 1); rb_jbuf_bool(&ctx->response, picture_ready);
        if (picture_ready) {
            OtPoint target_size = {picture_size.target.width, picture_size.target.height};
            rb_jbuf_key(&ctx->response, "picture_original_size_pt", 1);
            worksheet_transform_write_point(&ctx->response, picture_size.original_size);
            rb_jbuf_key(&ctx->response, "picture_target_size_pt", 1);
            worksheet_transform_write_point(&ctx->response, target_size);
        }
    }
    if (apply && spatial_details) {
        rb_jbuf_key(&ctx->response, "unselected_locations_unchanged", 1); rb_jbuf_bool(&ctx->response, 1);
    }
    if (apply && flip_signal_side) {
        rb_jbuf_key(&ctx->response, "signal_anchors_unchanged", 1); rb_jbuf_bool(&ctx->response, 1);
        rb_jbuf_key(&ctx->response, "tracked_signal_displays_unchanged", 1); rb_jbuf_bool(&ctx->response, 1);
    }
    rb_jbuf_key(&ctx->response, "dirty_before", 1); rb_jbuf_bool(&ctx->response, dirty);
    rb_jbuf_key(&ctx->response, "dirty_after", 1); rb_jbuf_bool(&ctx->response, dirty_after);
    rb_jbuf_key(&ctx->response, "topology_dirty_before", 1); rb_jbuf_bool(&ctx->response, topology_dirty);
    rb_jbuf_key(&ctx->response, "topology_dirty_after", 1); rb_jbuf_bool(&ctx->response, topology_dirty_after);
    rb_jbuf_key(&ctx->response, "tracked_topology_unchanged", 1); rb_jbuf_bool(&ctx->response, 1);
    rb_jbuf_key(&ctx->response, "before_selected_graphic_ids", 1);
    worksheet_selection_write_ids(&ctx->response, before);
    rb_jbuf_key(&ctx->response, "after_selected_graphic_ids", 1);
    worksheet_selection_write_ids(&ctx->response, after);
    rb_jbuf_key(&ctx->response, "before", 1);
    worksheet_transform_write_snapshot(&ctx->response, &before_state, spatial_details, flip_signal_side);
    rb_jbuf_key(&ctx->response, "after", 1);
    worksheet_transform_write_snapshot(&ctx->response, &after_state, spatial_details, flip_signal_side);
    end_ok_json(&ctx->response);
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Use a fixed worksheet transform; select local graphic IDs, or apply to explicit ordered IDs including both paired Ends");
    return;
translation_unavailable:
    write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_TRANSLATION_UNAVAILABLE",
                     "Use a nonzero grid movement with at least one movable view and all paired Ends, attached Signals, Edges and Instruments");
    return;
signal_side_unavailable:
    write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_SIGNAL_SIDE_UNAVAILABLE",
                     "Choose only exact local Signals with reciprocal End attachments and readable native display records");
    return;
alignment_unavailable:
    write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_ALIGNMENT_UNAVAILABLE",
                     "Use finite worksheet coordinates, positive snap grid spacing, and all views attached to moving Ends");
    return;
picture_unavailable:
    write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_PICTURE_SIZE_UNAVAILABLE",
                     "Select exactly one local Picture with a loaded image and valid native dimensions");
    return;
unsupported:
    write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_TRANSFORM_UNAVAILABLE",
                     "The exact active worksheet, selection, bounds or topology could not be verified");
    return;
mismatch:
    write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_TRANSFORM_READBACK_MISMATCH",
                     "Original worksheet identity, selection, geometry orientation, topology or dirty state differed; do not publish this session");
}

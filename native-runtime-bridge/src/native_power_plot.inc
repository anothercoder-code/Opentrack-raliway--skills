/* A stationary original simulation permits an exact power-log read and a chart update
 * using only stock OTPlot objects. Read-only requests omit the Plot ID. */
#define RB_POWER_SAMPLE_LIMIT 4096u

typedef struct {
    float time;
    float kw;
} RbPowerSample;

static int power_model_is_used(Id simulation, Id model)
{
    const Ivar *ivar = g_get_ivar(g_lookup("OTSim"), "usedPowerSuppliesList");
    Id list = NULL;
    unsigned count, index;
    if (!ivar) return 0;
    memcpy(&list, (const BYTE *)simulation + ivar->offset, sizeof(list));
    count = list ? UINT0(list, "count") : 0u;
    if (count > 100000u) return 0;
    for (index = 0; index < count; ++index) {
        if (AT(list, index) == model) return 1;
    }
    return 0;
}

static int power_plot_replace(Id doc, Id graphic, Id line_name, Id binding_name,
                              const RbPowerSample *samples, unsigned count)
{
    Id plots, previous = NULL, replacement, saved_points;
    Id x_name = make_nsstring_ansi("Time"), y_name = make_nsstring_ansi("[kW]");
    Id visible_y;
    unsigned total, index, position;
    if (!x_name || !y_name || !observe_exact_class(graphic, g_lookup("OTPlotModel")) ||
        SEND0(graphic, "document") != doc || !SEND0(graphic, "graphicView")) return 0;
    plots = SEND0(graphic, "plotArray");
    if (!plots || !CHAR1(plots, "isKindOfClass:", g_lookup("NSMutableArray"))) return 0;
    total = UINT0(plots, "count");
    if (total > 256u || UINT0(graphic, "numberOfOccupationPlots") ||
        UINT0(graphic, "numberOfBarPlots") || INT0(graphic, "yAxisType") != 0) return 0;
    visible_y = SEND0(graphic, "yLegend");
    if (total && (INT0(graphic, "xAxisType") != 1 || !visible_y ||
                  !CHAR1(visible_y, "isEqualToString:", y_name))) return 0;
    position = total;
    for (index = 0; index < total; ++index) {
        Id row = AT(plots, index);
        Id name = SEND0(row, "plotName");
        if (name && CHAR1(name, "isEqualToString:", line_name)) {
            Id binding = SEND0(row, "courseID");
            if (previous || !observe_exact_class(row, g_lookup("OTPlot")) ||
                INT0(row, "plotType") != 64 || !binding ||
                !CHAR1(binding, "isEqualToString:", binding_name) ||
                CHAR0(row, "overwriteData") || CHAR0(row, "plotOnline")) return 0;
            previous = row;
            position = index;
        }
    }
    replacement = SEND0(SEND0(g_lookup("OTPlot"), "alloc"), "init");
    if (!replacement) return 0;
    VOID0(replacement, "autorelease");
    VOID1(replacement, "setPlotName:", line_name);
    VOID1(replacement, "setCourseID:", binding_name);
    VOID_INT(replacement, "setPlotType:", 64);
    VOID_CHAR(replacement, "setAllowsOverwriteData:", 1);
    if (previous) {
        VOID_FLOAT(replacement, "setLineWidth:", FLOAT0(previous, "lineWidth"));
        VOID_INT(replacement, "setLineDash:", INT0(previous, "lineDash"));
        VOID1(replacement, "setLineColor:", SEND0(previous, "lineColor"));
    }
    for (index = 0; index < count; ++index) {
        Id point = SEND0(g_lookup("OTPlotPoint"), "alloc");
        if (!point) return 0;
        point = ((Id (__cdecl *)(Id, Sel, float, float))g_objc_send)(
            point, SEL("initWithX:andY:"), samples[index].time, samples[index].kw);
        if (!point) return 0;
        VOID0(point, "autorelease");
        VOID1(replacement, "addPlotPoint:", point);
    }
    saved_points = SEND0(replacement, "plotPointArray");
    if (!saved_points || UINT0(saved_points, "count") != count) return 0;
    for (index = 0; index < count; ++index) {
        Id point = AT(saved_points, index);
        if (FLOAT0(point, "getX") != samples[index].time || FLOAT0(point, "getY") != samples[index].kw) return 0;
    }

    if (previous) {
        ((void (__cdecl *)(Id, Sel, unsigned, Id))g_objc_send)(
            plots, SEL("replaceObjectAtIndex:withObject:"), position, replacement);
    } else {
        VOID1(plots, "addObject:", replacement);
    }
    if (!total) {
        VOID_INT(graphic, "setXAxisType:", 1);
        VOID1(graphic, "setXLegend:", x_name);
        VOID1(graphic, "setYLegend:", y_name);
    }
    VOID0(graphic, "calculateVisiblePointsAndResizeIfNeeded");
    VOID0(graphic, "updateView");
    VOID0(doc, "dirty");
    return UINT0(plots, "count") == total + (previous ? 0u : 1u) &&
           AT(plots, position) == replacement && CHAR0(doc, "isDirty");
}

static void handle_native_power_plot(RbExecCtx *ctx)
{
    const RbJsonValue *plot_value = rb_json_get(ctx->params, "plot_id");
    const RbJsonValue *limit_value = rb_json_get(ctx->params, "limit");
    const char *path = rb_json_as_string(rb_json_get(ctx->params, "document"));
    const char *expected = rb_json_as_string(rb_json_get(ctx->params, "expected_name"));
    int power_id, plot_id = 0, limit = (int)RB_POWER_SAMPLE_LIMIT;
    unsigned first, count, total, index;
    RbPausedIntervention step;
    RbPowerSample samples[RB_POWER_SAMPLE_LIMIT];
    float simulation_step, latest_sample_time;
    Id doc, power, graph, log, binding_name, line_name;
    char label[4u * RB_MAX_NAME_LEN + 1u], binding[RB_MAX_NAME_LEN + 2u], filename[RB_MAX_NAME_LEN + 12u];

    if (!ctx->params || !path || !expected || !*expected ||
        ctx->params->count != 3u + (plot_value ? 1u : 0u) + (limit_value ? 1u : 0u) ||
        !rb_json_as_int(rb_json_get(ctx->params, "power_id"), &power_id) || power_id < 0 ||
        (plot_value && (!rb_json_as_int(plot_value, &plot_id) || plot_id < 0)) ||
        (limit_value && (!rb_json_as_int(limit_value, &limit) || limit < 1 || limit > (int)RB_POWER_SAMPLE_LIMIT))) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Select a named native supply and optional worksheet Plot ID");
        return;
    }
    if (!g_gui_runfile[0] || !g_gui_started) goto unavailable;
    doc = paused_intervention_document(ctx, path, &step);
    if (!doc) return;
    simulation_step = FLOAT0(step.simulation, "simulationStep_s");
    /* Power is sampled at timeAfterStep, which can follow the scheduler's
     * exact breakpoint clock by at most one original integration step. */
    latest_sample_time = step.clock + simulation_step;
    if (!isfinite(simulation_step) || simulation_step <= 0.0f || !isfinite(latest_sample_time)) goto mismatch;
    power = find_graphic_by_id(doc, power_id);
    if (!observe_exact_class(power, g_lookup("OTPowerSupplyModel")) ||
        SEND0(power, "document") != doc || !power_model_is_used(step.simulation, power)) goto unavailable;
    read_nsstring_utf8(SEND0(power, "powerSupplyName"), label, sizeof(label));
    if (strcmp(label, expected)) goto unavailable;
    log = SEND0(power, "simLogPowerArray");
    if (!log) goto unavailable;
    total = UINT0(log, "count");
    count = total < (unsigned)limit ? total : (unsigned)limit;
    first = total - count;
    for (index = 0; index < count; ++index) {
        Id row = AT(log, first + index);
        char message[192];
        if (!observe_exact_class(row, g_lookup("OTSimLogPowerSupply"))) {
            _snprintf_s(message, sizeof(message), _TRUNCATE, "Unexpected original power-log object at row %u", first + index);
            write_error_json(&ctx->response, ctx->id_val, "NATIVE_STATE_MISMATCH", message);
            return;
        }
        samples[index].time = FLOAT0(row, "logTime_s");
        samples[index].kw = FLOAT0(row, "power_kW");
        if (!isfinite(samples[index].time) || !isfinite(samples[index].kw) ||
            samples[index].time < 0.0f || samples[index].time > latest_sample_time ||
            (index && samples[index].time < samples[index - 1u].time)) {
            _snprintf_s(message, sizeof(message), _TRUNCATE,
                        "Unverified original power-log row %u (time %.9g s, power %.9g kW, previous %.9g s, paused %.9g s, native step %.9g s)",
                        first + index, (double)samples[index].time, (double)samples[index].kw,
                        index ? (double)samples[index - 1u].time : -1.0, (double)step.clock,
                        (double)simulation_step);
            write_error_json(&ctx->response, ctx->id_val, "NATIVE_STATE_MISMATCH", message);
            return;
        }
    }
    if (!same_intervention_step(&step) || active_simulation() != step.simulation ||
        observe_float_bits(FLOAT0(step.simulation, "simulationStep_s")) != observe_float_bits(simulation_step)) goto mismatch;
    if (plot_value && count) {
        if (!utf8_to_ansi_text(label, binding, sizeof(binding))) goto unavailable;
        for (index = 0; binding[index]; ++index) {
            if (binding[index] == ' ') binding[index] = '_';
        }
        if (_snprintf_s(filename, sizeof(filename), _TRUNCATE, "OT_%s.Pt", binding) < 0) goto unavailable;
        binding_name = make_nsstring_ansi(binding);
        line_name = make_nsstring_ansi(filename);
        graph = find_graphic_by_id(doc, plot_id);
        if (!binding_name || !line_name || !power_plot_replace(doc, graph, line_name, binding_name, samples, count)) {
            write_error_json(&ctx->response, ctx->id_val, "POWER_PLOT_MISMATCH",
                             "Select a compatible original Plot that does not already own a conflicting power series");
            return;
        }
        if (!same_intervention_step(&step) || active_simulation() != step.simulation ||
            observe_float_bits(FLOAT0(step.simulation, "simulationStep_s")) != observe_float_bits(simulation_step)) goto mismatch;
    }

    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "power_id", 0); rb_jbuf_int(&ctx->response, power_id);
    rb_jbuf_key(&ctx->response, "power_supply_name", 1); rb_jbuf_str(&ctx->response, label);
    rb_jbuf_key(&ctx->response, "plot_id", 1);
    if (plot_value) rb_jbuf_int(&ctx->response, plot_id); else rb_jbuf_null(&ctx->response);
    rb_jbuf_key(&ctx->response, "plot_updated", 1); rb_jbuf_bool(&ctx->response, plot_value && count);
    rb_jbuf_key(&ctx->response, "simulation_time_s", 1); write_observe_time(&ctx->response, step.clock);
    rb_jbuf_key(&ctx->response, "simulation_step_s", 1); write_observe_time(&ctx->response, simulation_step);
    rb_jbuf_key(&ctx->response, "clock_f32_bits", 1); rb_jbuf_uint(&ctx->response, observe_float_bits(step.clock));
    rb_jbuf_key(&ctx->response, "first_log_index", 1); rb_jbuf_uint(&ctx->response, first);
    rb_jbuf_key(&ctx->response, "total_log_count", 1); rb_jbuf_uint(&ctx->response, total);
    rb_jbuf_key(&ctx->response, "samples_s_kw", 1); rb_jbuf_char(&ctx->response, '[');
    for (index = 0; index < count; ++index) {
        if (index) rb_jbuf_char(&ctx->response, ',');
        rb_jbuf_char(&ctx->response, '[');
        write_observe_time(&ctx->response, samples[index].time);
        rb_jbuf_char(&ctx->response, ',');
        write_observe_time(&ctx->response, samples[index].kw);
        rb_jbuf_char(&ctx->response, ']');
    }
    rb_jbuf_char(&ctx->response, ']');
    end_ok_json(&ctx->response);
    return;
unavailable:
    write_error_json(&ctx->response, ctx->id_val, "ORIGINAL_POWER_SOURCE_UNAVAILABLE",
                     "The selected named district is not active in the paused original GUI run");
    return;
mismatch:
    write_error_json(&ctx->response, ctx->id_val, "NATIVE_STATE_MISMATCH",
                     "The original power log or paused simulation step changed or is unreadable");
}


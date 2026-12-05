#ifndef RB_TEST_HARNESS
#define RB_TEST_HARNESS
#endif
#include "../src/bridge.c"
#include <assert.h>

/* Synthetic x86 Objective-C object graph for offline Named-Pipe + UI-thread testing.
 * No stock OpenTrack.exe is ever loaded or executed here. */

typedef enum {
    MK_CLASS = 1,
    MK_APP,
    MK_CONTROLLER,
    MK_ARRAY,
    MK_STRING,
    MK_POOL,
    MK_DOC,
    MK_DOCVIEW,
    MK_END,
    MK_EDGE,
    MK_ELEMENT,
    MK_ROUTE,
    MK_EXCEPTION
} MockKind;

typedef struct MockObj MockObj;

struct MockObj {
    MockKind kind;
    int id_num;
    int alive;
    char class_name[32];
    char text[512];
    /* Array fields */
    MockObj *items[256];
    unsigned count;
    /* Doc fields */
    MockObj *doc_view;
    MockObj *graphic_array;
    RbWorksheetGrid grid;
    char file_path[512];
    int dirty;
    int next_graphic_id;
    /* End fields */
    OtLoc loc;
    int station_end_type;
    MockObj *related;
    MockObj *first_edge;
    MockObj *second_edge;
    MockObj *element;
    MockObj *route_list;
    char vertex_name[128];
    float switch_time_s;
    int switch_default_pos;
    int has_insulated_joint;
    int has_axle_counter;
    /* Edge fields */
    MockObj *end1;
    MockObj *end2;
    int length;
    float gradient;
    float radius;
    char track_name[128];
    char line_name[128];
    int equal_speed;
    MockObj *speed_keys;
    int speed12[8];
    int speed21[8];
    MockObj *xlink_to;
    MockObj *xlink_from;
    /* Element fields */
    MockObj *ends;
    MockObj *owner_doc;
    /* Route fields */
    MockObj *first_end;
    MockObj *last_end;
    MockObj *graphic_view;
    int is_selected;
};

static MockObj *g_pool_objs[2048];
static unsigned g_pool_count = 0;
static MockObj *g_classes[32];
static unsigned g_class_count = 0;

static MockObj *g_app = NULL;
static MockObj *g_controller = NULL;
static MockObj *g_doc_list = NULL;

static int g_mock_force_alert_on_open = 0;
static int g_mock_force_exception = 0;
static int g_mock_last_close_ask = -1;
static int g_mock_last_reset_ask = -1;
static const char *g_mock_last_detector_selector = NULL;
static int g_mock_search_calls = 0;
static int g_mock_fetch_calls = 0;
static int g_mock_archive_calls = 0;

static int g_mock_ret_is_float = 0;
static float g_mock_ret_float = 0.0f;

static MockObj *mock_new(MockKind kind)
{
    MockObj *obj = (MockObj *)calloc(1, sizeof(MockObj));
    assert(obj != NULL && g_pool_count < 2048);
    obj->kind = kind;
    obj->alive = 1;
    g_pool_objs[g_pool_count++] = obj;
    return obj;
}

static MockObj *mock_str(const char *text)
{
    MockObj *obj = mock_new(MK_STRING);
    strncpy_s(obj->text, sizeof(obj->text), text ? text : "", _TRUNCATE);
    return obj;
}

static void arr_add(MockObj *arr, MockObj *item)
{
    assert(arr && arr->kind == MK_ARRAY && arr->count < 256);
    arr->items[arr->count++] = item;
}

static int arr_contains(MockObj *arr, MockObj *item)
{
    unsigned idx;
    if (!arr || arr->kind != MK_ARRAY) return 0;
    for (idx = 0; idx < arr->count; ++idx) {
        if (arr->items[idx] == item) return 1;
    }
    return 0;
}

static void arr_remove(MockObj *arr, MockObj *item)
{
    unsigned idx;
    if (!arr || arr->kind != MK_ARRAY) return;
    for (idx = 0; idx < arr->count; ++idx) {
        if (arr->items[idx] == item) {
            memmove(&arr->items[idx], &arr->items[idx + 1], (arr->count - idx - 1) * sizeof(MockObj *));
            --arr->count;
            return;
        }
    }
}

static Id __cdecl mock_lookup(const char *name)
{
    unsigned idx;
    for (idx = 0; idx < g_class_count; ++idx) {
        if (strcmp(g_classes[idx]->class_name, name) == 0) return g_classes[idx];
    }
    {
        MockObj *cls = mock_new(MK_CLASS);
        strncpy_s(cls->class_name, sizeof(cls->class_name), name, _TRUNCATE);
        assert(g_class_count < 32);
        g_classes[g_class_count++] = cls;
        return cls;
    }
}

static Sel __cdecl mock_selector(const char *name)
{
    return (Sel)(void *)name;
}

static MockObj *mock_create_element_for_end(MockObj *end_obj)
{
    MockObj *elem = mock_new(MK_ELEMENT);
    MockObj *doc = end_obj->owner_doc;
    elem->owner_doc = doc;
    elem->id_num = doc->next_graphic_id++;
    elem->ends = mock_new(MK_ARRAY);
    arr_add(elem->ends, end_obj);
    end_obj->element = elem;
    arr_add(doc->graphic_array, elem);
    return elem;
}

static void mock_merge_elem_pair(MockObj *dest_elem, MockObj *edge1, MockObj *edge2)
{
    MockObj *old_elem = edge2->end1 ? edge2->end1->element : NULL;
    unsigned idx;
    (void)edge1;
    if (!old_elem || old_elem == dest_elem) return;
    for (idx = 0; idx < old_elem->ends->count; ++idx) {
        MockObj *e = old_elem->ends->items[idx];
        if (!arr_contains(dest_elem->ends, e)) arr_add(dest_elem->ends, e);
        e->element = dest_elem;
    }
    old_elem->ends->count = 0;
    arr_remove(dest_elem->owner_doc->graphic_array, old_elem);
}

static void *__cdecl mock_send_impl(Id raw_obj, Sel raw_sel, unsigned a1, unsigned a2, unsigned a3)
{
    MockObj *obj = (MockObj *)raw_obj;
    const char *sel = (const char *)raw_sel;
    g_mock_ret_is_float = 0;
    g_mock_ret_float = 0.0f;
    if (!obj || !sel) return NULL;

    /* Class messages */
    if (obj->kind == MK_CLASS) {
        if (strcmp(sel, "sharedApplication") == 0) return g_app;
        if (strcmp(sel, "documentList") == 0) return g_doc_list;
        if (strcmp(sel, "stringWithCString:") == 0) return mock_str((const char *)a1);
        if (strcmp(sel, "alloc") == 0) {
            if (strcmp(obj->class_name, "NSAutoreleasePool") == 0) return mock_new(MK_POOL);
            if (strcmp(obj->class_name, "OTEndModel") == 0) return mock_new(MK_END);
            if (strcmp(obj->class_name, "OTEdgeModel") == 0) return mock_new(MK_EDGE);
            if (strcmp(obj->class_name, "OTElement") == 0) return mock_new(MK_ELEMENT);
            if (strcmp(obj->class_name, "NSMutableArray") == 0) return mock_new(MK_ARRAY);
            return mock_new(MK_POOL);
        }
        if (strcmp(sel, "archiveRootObject:toFile:") == 0) {
            MockObj *doc = (MockObj *)a1;
            MockObj *path_obj = (MockObj *)a2;
            HANDLE fh;
            char payload[128];
            DWORD wrote = 0;
            ++g_mock_archive_calls;
            fh = CreateFileA(path_obj->text, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
            if (fh == INVALID_HANDLE_VALUE) return (void *)0;
            _snprintf_s(payload, sizeof(payload), _TRUNCATE, "MOCK_NSARCHIVER_DOC graphics=%u\n", doc->graphic_array->count);
            WriteFile(fh, payload, (DWORD)strlen(payload), &wrote, NULL);
            CloseHandle(fh);
            return (void *)1;
        }
        return NULL;
    }

    if (strcmp(sel, "init") == 0 || strcmp(sel, "initWithCapacity:") == 0) return obj;
    if (strcmp(sel, "release") == 0) return NULL;
    if (strcmp(sel, "cString") == 0) return obj->text;
    if (strcmp(sel, "reason") == 0) return mock_str(obj->text);
    if (strcmp(sel, "delegate") == 0) return g_controller;
    if (strcmp(sel, "count") == 0 && (obj->kind == MK_ARRAY || obj->kind == MK_ROUTE)) return (void *)(ULONG_PTR)obj->count;
    if (strcmp(sel, "objectAtIndex:") == 0 && obj->kind == MK_ARRAY) return (a1 < obj->count) ? obj->items[a1] : NULL;
    if (strcmp(sel, "addObject:") == 0) { arr_add(obj, (MockObj *)a1); return NULL; }

    /* OTController */
    if (obj->kind == MK_CONTROLLER) {
        if (strcmp(sel, "doOpen:asGModel:openWithoutImages:") == 0) {
            MockObj *path_s = (MockObj *)a1;
            MockObj *doc;
            if (g_mock_force_alert_on_open) {
                rb_test_trigger_modal_alert(mock_str("Open Error"), mock_str("Simulated corrupt file alert"));
                return NULL;
            }
            doc = mock_new(MK_DOC);
            doc->doc_view = mock_new(MK_DOCVIEW);
            doc->doc_view->owner_doc = doc;
            doc->graphic_array = mock_new(MK_ARRAY);
            doc->graphic_view = mock_new(MK_ARRAY);
            doc->next_graphic_id = 100;
            strncpy_s(doc->file_path, sizeof(doc->file_path), path_s->text, _TRUNCATE);
            arr_add(g_doc_list, doc);
            return doc;
        }
        if (strcmp(sel, "docClose:ask:") == 0) {
            MockObj *doc = (MockObj *)a1;
            g_mock_last_close_ask = (int)(signed char)(a2 & 0xFF);
            arr_remove(g_doc_list, doc);
            return (void *)1;
        }
        return NULL;
    }

    /* OTDocument */
    if (obj->kind == MK_DOC) {
        if (strcmp(sel, "documentView") == 0) return obj->doc_view;
        if (strcmp(sel, "graphicArray") == 0) return obj->graphic_array;
        if (strcmp(sel, "gridParams") == 0) return &obj->grid;
        if (strcmp(sel, "docFileName") == 0) return mock_str(obj->file_path);
        if (strcmp(sel, "numberOfSelectedEnds") == 0) return NULL;
        if (strcmp(sel, "setDirty:") == 0) { obj->dirty = (int)(signed char)(a1 & 0xFF); return NULL; }
        if (strcmp(sel, "resetElementsOfArray:andCreateElementsForArray:askToReset:") == 0) {
            MockObj *elems = (MockObj *)a1;
            unsigned idx, jdx;
            g_mock_last_reset_ask = (int)(signed char)(a3 & 0xFF);
            for (idx = 0; idx < elems->count; ++idx) {
                MockObj *el = elems->items[idx];
                MockObj *saved_ends[64];
                unsigned saved_n = el->ends->count;
                for (jdx = 0; jdx < saved_n && jdx < 64; ++jdx) saved_ends[jdx] = el->ends->items[jdx];
                el->ends->count = 0;
                arr_remove(obj->graphic_array, el);
                for (jdx = 0; jdx < saved_n && jdx < 64; ++jdx) {
                    mock_create_element_for_end(saved_ends[jdx]);
                }
            }
            return NULL;
        }
        if (strcmp(sel, "placeInsulatedJointsForRouteReleaseGroups:") == 0 ||
            strcmp(sel, "placeAxleCountersForRouteReleaseGroups:") == 0 ||
            strcmp(sel, "adjustRouteReleaseGroupsBasedOnInsulatedJointsAndAxleCounters:") == 0) {
            g_mock_last_detector_selector = sel;
            return NULL;
        }
        return NULL;
    }

    if (obj->kind == MK_DOCVIEW && strcmp(sel, "grid:") == 0) {
        const RbWorksheetGrid *grid = &obj->owner_doc->grid;
        OtPoint *point = (OtPoint *)a1;
        assert(grid->x > 0 && grid->y > 0);
        point->x = (float)(floor(point->x / (double)grid->x + 0.5) * grid->x);
        point->y = (float)(floor(point->y / (double)grid->y + 0.5) * grid->y);
        return NULL;
    }

    /* Common GraphicModel */
    if (strcmp(sel, "identification") == 0) return (void *)(INT_PTR)obj->id_num;
    if (strcmp(sel, "isEndModel") == 0) return (void *)(obj->kind == MK_END ? 1 : 0);
    if (strcmp(sel, "isEdgeModel") == 0) return (void *)(obj->kind == MK_EDGE ? 1 : 0);
    if (strcmp(sel, "isElement") == 0) return (void *)(obj->kind == MK_ELEMENT ? 1 : 0);
    if (strcmp(sel, "graphicView") == 0) return obj->graphic_view;
    if (strcmp(sel, "isSelected") == 0) return (void *)(INT_PTR)obj->is_selected;

    /* OTEndModel */
    if (obj->kind == MK_END) {
        if (strcmp(sel, "init::") == 0) {
            const OtLoc *loc = (const OtLoc *)a1;
            MockObj *dv = (MockObj *)a2;
            obj->loc = *loc;
            obj->owner_doc = dv->owner_doc;
            obj->graphic_view = mock_new(MK_ARRAY);
            obj->id_num = obj->owner_doc->next_graphic_id++;
            obj->station_end_type = 1;
            obj->switch_default_pos = 1;
            obj->route_list = mock_new(MK_ARRAY);
            arr_add(obj->owner_doc->graphic_array, obj);
            return obj;
        }
        if (strcmp(sel, "loc:") == 0) { *(OtLoc *)a1 = obj->loc; return NULL; }
        if (strcmp(sel, "setStationEndType:") == 0) { obj->station_end_type = (int)a1; return NULL; }
        if (strcmp(sel, "stationEndType") == 0) return (void *)(INT_PTR)obj->station_end_type;
        if (strcmp(sel, "setRelated:") == 0) { obj->related = (MockObj *)a1; return NULL; }
        if (strcmp(sel, "related") == 0) return obj->related;
        if (strcmp(sel, "getFirstEdge") == 0) return obj->first_edge;
        if (strcmp(sel, "getSecondEdge") == 0) return obj->second_edge;
        if (strcmp(sel, "element") == 0) return obj->element;
        if (strcmp(sel, "routeList") == 0) return obj->route_list;
        if (strcmp(sel, "vertexName") == 0) return mock_str(obj->vertex_name);
        if (strcmp(sel, "setVertexName:") == 0) {
            MockObj *s = (MockObj *)a1;
            strncpy_s(obj->vertex_name, sizeof(obj->vertex_name), s ? s->text : "", _TRUNCATE);
            return NULL;
        }
        if (strcmp(sel, "switchTime_s") == 0) { g_mock_ret_is_float = 1; g_mock_ret_float = obj->switch_time_s; return NULL; }
        if (strcmp(sel, "setSwitchTime_s:") == 0) { memcpy(&obj->switch_time_s, &a1, 4); return NULL; }
        if (strcmp(sel, "switchDefaultPosition") == 0) return (void *)(INT_PTR)obj->switch_default_pos;
        if (strcmp(sel, "setSwitchDefaultPosition:") == 0) { obj->switch_default_pos = (int)a1; return NULL; }
        if (strcmp(sel, "hasInsulatedJoint") == 0) return (void *)(INT_PTR)obj->has_insulated_joint;
        if (strcmp(sel, "setHasInsulatedJoint:") == 0) { obj->has_insulated_joint = (int)(signed char)(a1 & 0xFF); return NULL; }
        if (strcmp(sel, "hasAxleCounter") == 0) return (void *)(INT_PTR)obj->has_axle_counter;
        if (strcmp(sel, "setHasAxleCounter:") == 0) { obj->has_axle_counter = (int)(signed char)(a1 & 0xFF); return NULL; }
        if (strcmp(sel, "isSwitch") == 0) return (void *)(obj->related && obj->related->first_edge && obj->related->second_edge ? 1 : 0);
        if (strcmp(sel, "searchRoutes") == 0) { ++g_mock_search_calls; return NULL; }
        if (strcmp(sel, "fetchRoutes") == 0) {
            ++g_mock_fetch_calls;
            if (obj->first_edge) {
                MockObj *rt = mock_new(MK_ROUTE);
                MockObj *other = (obj->first_edge->end1 == obj) ? obj->first_edge->end2 : obj->first_edge->end1;
                _snprintf_s(rt->text, sizeof(rt->text), _TRUNCATE, "R_%d_%d", obj->id_num, other ? other->id_num : 0);
                rt->first_end = obj;
                rt->last_end = other;
                rt->count = 2;
                obj->route_list->count = 0;
                arr_add(obj->route_list, rt);
            }
            return NULL;
        }
        if (strcmp(sel, "delete") == 0) {
            arr_remove(obj->owner_doc->graphic_array, obj);
            return NULL;
        }
        return NULL;
    }

    /* OTEdgeModel */
    if (obj->kind == MK_EDGE) {
        if (strcmp(sel, "initFromEnds:::") == 0) {
            MockObj *e1 = (MockObj *)a1;
            MockObj *e2 = (MockObj *)a2;
            MockObj *dv = (MockObj *)a3;
            obj->end1 = e1;
            obj->end2 = e2;
            obj->owner_doc = dv->owner_doc;
            obj->graphic_view = mock_new(MK_ARRAY);
            obj->id_num = obj->owner_doc->next_graphic_id++;
            obj->length = 100;
            obj->equal_speed = 1;
            obj->speed_keys = mock_new(MK_ARRAY);
            arr_add(obj->speed_keys, mock_str("Cat1"));
            arr_add(obj->speed_keys, mock_str("Cat2"));
            obj->speed12[0] = 80; obj->speed21[0] = 80;
            obj->speed12[1] = 60; obj->speed21[1] = 60;
            if (!e1->first_edge) e1->first_edge = obj; else e1->second_edge = obj;
            if (!e2->first_edge) e2->first_edge = obj; else e2->second_edge = obj;
            /* Native auto-union of endpoints into one OTElement */
            if (e1->element && e2->element && e1->element != e2->element) {
                MockObj *old_el = e2->element;
                unsigned idx;
                for (idx = 0; idx < old_el->ends->count; ++idx) {
                    MockObj *m = old_el->ends->items[idx];
                    if (!arr_contains(e1->element->ends, m)) arr_add(e1->element->ends, m);
                    m->element = e1->element;
                }
                arr_remove(obj->owner_doc->graphic_array, old_el);
            }
            arr_add(obj->owner_doc->graphic_array, obj);
            return obj;
        }
        if (strcmp(sel, "end1") == 0) return obj->end1;
        if (strcmp(sel, "end2") == 0) return obj->end2;
        if (strcmp(sel, "element") == 0) return obj->end1 ? obj->end1->element : NULL;
        if (strcmp(sel, "length") == 0) return (void *)(INT_PTR)obj->length;
        if (strcmp(sel, "setLength:") == 0) { obj->length = (int)a1; return NULL; }
        if (strcmp(sel, "gradient") == 0) { g_mock_ret_is_float = 1; g_mock_ret_float = obj->gradient; return NULL; }
        if (strcmp(sel, "setGradient:") == 0) { memcpy(&obj->gradient, &a1, 4); return NULL; }
        if (strcmp(sel, "radius") == 0) { g_mock_ret_is_float = 1; g_mock_ret_float = obj->radius; return NULL; }
        if (strcmp(sel, "setRadius:") == 0) { memcpy(&obj->radius, &a1, 4); return NULL; }
        if (strcmp(sel, "trackName") == 0) return mock_str(obj->track_name);
        if (strcmp(sel, "setTrackName:") == 0) { strncpy_s(obj->track_name, sizeof(obj->track_name), ((MockObj *)a1)->text, _TRUNCATE); return NULL; }
        if (strcmp(sel, "lineName") == 0) return mock_str(obj->line_name);
        if (strcmp(sel, "setLineName:") == 0) { strncpy_s(obj->line_name, sizeof(obj->line_name), ((MockObj *)a1)->text, _TRUNCATE); return NULL; }
        if (strcmp(sel, "equalSpeed") == 0) return (void *)(INT_PTR)obj->equal_speed;
        if (strcmp(sel, "setEqualSpeed:") == 0) { obj->equal_speed = (int)(signed char)(a1 & 0xFF); return NULL; }
        if (strcmp(sel, "speedKeys") == 0) return obj->speed_keys;
        if (strcmp(sel, "setSpeed12:atIndex:") == 0) { if (a2 < 8) obj->speed12[a2] = (int)a1; return NULL; }
        if (strcmp(sel, "setSpeed21:atIndex:") == 0) { if (a2 < 8) obj->speed21[a2] = (int)a1; return NULL; }
        if (strcmp(sel, "speed12AtIndex:") == 0) return (void *)(INT_PTR)(a1 < 8 ? obj->speed12[a1] : 0);
        if (strcmp(sel, "speed21AtIndex:") == 0) return (void *)(INT_PTR)(a1 < 8 ? obj->speed21[a1] : 0);
        if (strcmp(sel, "xLinkTo") == 0) return obj->xlink_to;
        if (strcmp(sel, "xLinkFrom") == 0) return obj->xlink_from;
        if (strcmp(sel, "setXLinkTo:") == 0) { obj->xlink_to = (MockObj *)a1; return NULL; }
        if (strcmp(sel, "setXLinkFrom:") == 0) { obj->xlink_from = (MockObj *)a1; return NULL; }
        if (strcmp(sel, "removeXLinkTo") == 0) { obj->xlink_to = NULL; return NULL; }
        if (strcmp(sel, "removeXLinkFrom") == 0) { obj->xlink_from = NULL; return NULL; }
        if (strcmp(sel, "deleteXLink") == 0) {
            if (obj->xlink_to) {
                obj->xlink_to->xlink_from = NULL;
                obj->xlink_to = NULL;
            }
            return NULL;
        }
        if (strcmp(sel, "delete") == 0) {
            if (obj->end1) {
                if (obj->end1->first_edge == obj) { obj->end1->first_edge = obj->end1->second_edge; obj->end1->second_edge = NULL; }
                else if (obj->end1->second_edge == obj) obj->end1->second_edge = NULL;
            }
            if (obj->end2) {
                if (obj->end2->first_edge == obj) { obj->end2->first_edge = obj->end2->second_edge; obj->end2->second_edge = NULL; }
                else if (obj->end2->second_edge == obj) obj->end2->second_edge = NULL;
            }
            if (obj->xlink_to) obj->xlink_to->xlink_from = NULL;
            if (obj->xlink_from) obj->xlink_from->xlink_to = NULL;
            arr_remove(obj->owner_doc->graphic_array, obj);
            return NULL;
        }
        return NULL;
    }

    /* OTElement */
    if (obj->kind == MK_ELEMENT) {
        if (strcmp(sel, "initWithEnd:") == 0) {
            MockObj *e = (MockObj *)a1;
            obj->owner_doc = e->owner_doc;
            obj->graphic_view = mock_new(MK_ARRAY);
            obj->id_num = obj->owner_doc->next_graphic_id++;
            obj->ends = mock_new(MK_ARRAY);
            arr_add(obj->ends, e);
            e->element = obj;
            arr_add(obj->owner_doc->graphic_array, obj);
            return obj;
        }
        if (strcmp(sel, "ends") == 0) return obj->ends;
        if (strcmp(sel, "unionEdgeElements::") == 0) {
            mock_merge_elem_pair(obj, (MockObj *)a1, (MockObj *)a2);
            return obj;
        }
        return NULL;
    }

    /* OTRoute */
    if (obj->kind == MK_ROUTE) {
        if (strcmp(sel, "routeName") == 0) return mock_str(obj->text);
        if (strcmp(sel, "firstEnd") == 0) return obj->first_end;
        if (strcmp(sel, "lastEnd") == 0) return obj->last_end;
        return NULL;
    }
    return NULL;
}

__declspec(naked) static void __cdecl mock_send_trampoline(void)
{
    __asm {
        push dword ptr [esp+20]
        push dword ptr [esp+20]
        push dword ptr [esp+20]
        push dword ptr [esp+20]
        push dword ptr [esp+20]
        call mock_send_impl
        add esp, 20
        cmp dword ptr [g_mock_ret_is_float], 0
        je done_ret
        fld dword ptr [g_mock_ret_float]
    done_ret:
        ret
    }
}

static int mock_exception_invoke(RbExceptionAction action, void *context, RbException *error)
{
    if (g_mock_force_exception) {
        MockObj *ex = mock_new(MK_EXCEPTION);
        strncpy_s(ex->text, sizeof(ex->text), "Simulated NSInvalidArgumentException", _TRUNCATE);
        if (error) {
            error->code = 100000u;
            error->exception = ex;
            error->data1 = ex;
        }
        return 0;
    }
    action(context);
    return 1;
}

static const char *kTestNonce = "abcdef0123456789abcdef0123456789";
static DWORD g_main_tid = 0;
static int g_client_tests_passed = 0;

static RbJsonValue *rpc_call(HANDLE pipe, const char *req_json)
{
    DWORD wrote = 0;
    size_t len = strlen(req_json);
    char resp[65536];
    size_t used = 0;
    char err[128];
    RbJsonValue *parsed;

    assert(WriteFile(pipe, req_json, (DWORD)len, &wrote, NULL) && wrote == len);
    assert(WriteFile(pipe, "\n", 1, &wrote, NULL) && wrote == 1);
    while (used + 1 < sizeof(resp)) {
        char ch = 0;
        DWORD got = 0;
        assert(ReadFile(pipe, &ch, 1, &got, NULL) && got == 1);
        if (ch == '\n') break;
        if (ch != '\r') resp[used++] = ch;
    }
    resp[used] = 0;
    parsed = rb_json_parse(resp, used, err, sizeof(err));
    if (!parsed) fprintf(stderr, "invalid RPC JSON (%s): %s\n", err, resp);
    assert(parsed != NULL);
    return parsed;
}

static void escape_json_path(const char *src, char *dst, size_t cap)
{
    size_t out = 0;
    while (*src && out + 2 < cap) {
        if (*src == '\\' || *src == '"') dst[out++] = '\\';
        dst[out++] = *src++;
    }
    dst[out] = 0;
}

static DWORD WINAPI client_test_thread(LPVOID unused)
{
    HANDLE pipe = INVALID_HANDLE_VALUE;
    int attempt;
    WCHAR temp_dir[MAX_PATH];
    WCHAR src_w[MAX_PATH];
    WCHAR save_w[MAX_PATH];
    char src_u8[MAX_PATH * 3];
    char save_u8[MAX_PATH * 3];
    char src_esc[MAX_PATH * 4];
    char save_esc[MAX_PATH * 4];
    char req[2048];
    HANDLE fh;
    RbJsonValue *r;
    int ok = 0, val = 0;
    int doc_h = 0;
    int v1_e1 = 0, v1_e2 = 0, v2_e1 = 0, v2_e2 = 0, v3_e1 = 0, v3_e2 = 0, v4_e1 = 0, v4_e2 = 0;
    int edge1 = 0, edge2 = 0, edge3 = 0, merged_el = 0;
    (void)unused;

    for (attempt = 0; attempt < 50; ++attempt) {
        pipe = CreateFileW(g_pipe_name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (pipe != INVALID_HANDLE_VALUE) break;
        Sleep(20);
    }
    assert(pipe != INVALID_HANDLE_VALUE);

    assert(GetTempPathW(MAX_PATH, temp_dir) > 0);
    _snwprintf_s(src_w, MAX_PATH, _TRUNCATE, L"%srb_adapt_src_%lu.opentrack", temp_dir, GetCurrentProcessId());
    _snwprintf_s(save_w, MAX_PATH, _TRUNCATE, L"%srb_adapt_out_%lu.opentrack", temp_dir, GetCurrentProcessId());
    DeleteFileW(save_w);
    fh = CreateFileW(src_w, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    assert(fh != INVALID_HANDLE_VALUE);
    CloseHandle(fh);
    WideCharToMultiByte(CP_UTF8, 0, src_w, -1, src_u8, sizeof(src_u8), NULL, NULL);
    WideCharToMultiByte(CP_UTF8, 0, save_w, -1, save_u8, sizeof(save_u8), NULL, NULL);
    escape_json_path(src_u8, src_esc, sizeof(src_esc));
    escape_json_path(save_u8, save_esc, sizeof(save_esc));

    /* 1. Unauthorized nonce rejected */
    r = rpc_call(pipe, "{\"id\":1,\"nonce\":\"00000000000000000000000000000000\",\"op\":\"health\",\"params\":{}}");
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && !ok);
    assert(strcmp(rb_json_as_string(rb_json_get(rb_json_get(r, "error"), "code")), "UNAUTHORIZED") == 0);
    rb_json_free(r);
    ++g_client_tests_passed;

    /* 2. Disallowed op rejected */
    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":2,\"nonce\":\"%s\",\"op\":\"objc_msgSend\",\"params\":{}}", kTestNonce);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && !ok);
    assert(strcmp(rb_json_as_string(rb_json_get(rb_json_get(r, "error"), "code")), "OP_NOT_ALLOWED") == 0);
    rb_json_free(r);
    ++g_client_tests_passed;

    /* 3. health */
    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":3,\"nonce\":\"%s\",\"op\":\"health\",\"params\":{}}", kTestNonce);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && ok);
    assert(rb_json_as_int(rb_json_get(rb_json_get(r, "result"), "allowlisted_ops"), &val) && (unsigned)val == rb_policy_allowlist_count());
    rb_json_free(r);
    ++g_client_tests_passed;

    /* 4. open_document missing file fails closed */
    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":4,\"nonce\":\"%s\",\"op\":\"open_document\",\"params\":{\"file_path\":\"%s\"}}",
                kTestNonce, save_esc);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && !ok);
    assert(strcmp(rb_json_as_string(rb_json_get(rb_json_get(r, "error"), "code")), "INVALID_PATH") == 0);
    rb_json_free(r);
    ++g_client_tests_passed;

    /* 5. open_document valid file */
    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":5,\"nonce\":\"%s\",\"op\":\"open_document\",\"params\":{\"file_path\":\"%s\",\"open_without_images\":true}}",
                kTestNonce, src_esc);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && ok);
    assert(rb_json_as_int(rb_json_get(rb_json_get(r, "result"), "doc_handle"), &doc_h) && doc_h == 1);
    rb_json_free(r);
    ++g_client_tests_passed;

    /* 6. create_double_vertex x4 (horizontal + vertical) */
    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":6,\"nonce\":\"%s\",\"op\":\"create_double_vertex\",\"params\":{\"doc_handle\":%d,\"x\":100,\"y\":100,\"orientation\":\"horizontal\",\"station_end_type\":1,\"vertex_name\":\"NW\"}}",
                kTestNonce, doc_h);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && ok);
    assert(rb_json_as_int(rb_json_get(rb_json_get(r, "result"), "end1_id"), &v1_e1));
    assert(rb_json_as_int(rb_json_get(rb_json_get(r, "result"), "end2_id"), &v1_e2));
    rb_json_free(r);

    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":7,\"nonce\":\"%s\",\"op\":\"create_double_vertex\",\"params\":{\"doc_handle\":%d,\"x\":100,\"y\":200,\"orientation\":\"horizontal\",\"station_end_type\":1,\"vertex_name\":\"SW\"}}",
                kTestNonce, doc_h);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && ok);
    assert(rb_json_as_int(rb_json_get(rb_json_get(r, "result"), "end1_id"), &v2_e1));
    assert(rb_json_as_int(rb_json_get(rb_json_get(r, "result"), "end2_id"), &v2_e2));
    rb_json_free(r);

    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":8,\"nonce\":\"%s\",\"op\":\"create_double_vertex\",\"params\":{\"doc_handle\":%d,\"x\":300,\"y\":100,\"orientation\":\"horizontal\",\"station_end_type\":2,\"vertex_name\":\"NE\"}}",
                kTestNonce, doc_h);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && ok);
    assert(rb_json_as_int(rb_json_get(rb_json_get(r, "result"), "end1_id"), &v3_e1));
    assert(rb_json_as_int(rb_json_get(rb_json_get(r, "result"), "end2_id"), &v3_e2));
    rb_json_free(r);

    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":9,\"nonce\":\"%s\",\"op\":\"create_double_vertex\",\"params\":{\"doc_handle\":%d,\"x\":300,\"y\":200,\"orientation\":\"vertical\",\"station_end_type\":1,\"vertex_name\":\"SE\"}}",
                kTestNonce, doc_h);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && ok);
    assert(rb_json_as_int(rb_json_get(rb_json_get(r, "result"), "end1_id"), &v4_e1));
    assert(rb_json_as_int(rb_json_get(rb_json_get(r, "result"), "end2_id"), &v4_e2));
    rb_json_free(r);
    ++g_client_tests_passed;

    /* 7. create_edge (single slip: NW->SE, SW->NE, NW->NE) + reject related-pair edge */
    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":10,\"nonce\":\"%s\",\"op\":\"create_edge\",\"params\":{\"doc_handle\":%d,\"end1_id\":%d,\"end2_id\":%d}}",
                kTestNonce, doc_h, v1_e1, v1_e2);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && !ok);
    assert(strcmp(rb_json_as_string(rb_json_get(rb_json_get(r, "error"), "code")), "TOPOLOGY_ERROR") == 0);
    rb_json_free(r);

    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":11,\"nonce\":\"%s\",\"op\":\"create_edge\",\"params\":{\"doc_handle\":%d,\"end1_id\":%d,\"end2_id\":%d,\"length\":45,\"track_name\":\"X1\"}}",
                kTestNonce, doc_h, v1_e2, v4_e1);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && ok);
    assert(rb_json_as_int(rb_json_get(rb_json_get(r, "result"), "edge_id"), &edge1));
    rb_json_free(r);

    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":12,\"nonce\":\"%s\",\"op\":\"create_edge\",\"params\":{\"doc_handle\":%d,\"end1_id\":%d,\"end2_id\":%d,\"length\":45,\"track_name\":\"X2\"}}",
                kTestNonce, doc_h, v2_e2, v3_e1);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && ok);
    assert(rb_json_as_int(rb_json_get(rb_json_get(r, "result"), "edge_id"), &edge2));
    rb_json_free(r);

    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":13,\"nonce\":\"%s\",\"op\":\"create_edge\",\"params\":{\"doc_handle\":%d,\"end1_id\":%d,\"end2_id\":%d,\"length\":42,\"radius\":190.5,\"track_name\":\"SLIP1\"}}",
                kTestNonce, doc_h, v1_e2, v3_e1);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && ok);
    assert(rb_json_as_int(rb_json_get(rb_json_get(r, "result"), "edge_id"), &edge3));
    rb_json_free(r);

    /* Reject 3rd edge on v1_e2 (already has 2 edges) */
    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":14,\"nonce\":\"%s\",\"op\":\"create_edge\",\"params\":{\"doc_handle\":%d,\"end1_id\":%d,\"end2_id\":%d}}",
                kTestNonce, doc_h, v1_e2, v2_e1);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && !ok);
    assert(strcmp(rb_json_as_string(rb_json_get(rb_json_get(r, "error"), "code")), "TOPOLOGY_ERROR") == 0);
    rb_json_free(r);
    ++g_client_tests_passed;

    /* 8. set_edge_attrs & set_end_attrs */
    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":15,\"nonce\":\"%s\",\"op\":\"set_edge_attrs\",\"params\":{\"doc_handle\":%d,\"edge_id\":%d,\"length\":50,\"gradient\":2.5,\"radius\":300,\"track_name\":\"SLIP_N\",\"line_name\":\"THROAT\",\"equal_speed\":false,\"speeds\":[{\"index\":0,\"speed12\":40,\"speed21\":35}]}}",
                kTestNonce, doc_h, edge3);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && ok);
    rb_json_free(r);

    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":16,\"nonce\":\"%s\",\"op\":\"set_end_attrs\",\"params\":{\"doc_handle\":%d,\"end_id\":%d,\"vertex_name\":\"SW_NW\",\"switch_time_s\":4.5,\"switch_default_position\":2,\"has_insulated_joint\":true,\"has_axle_counter\":true}}",
                kTestNonce, doc_h, v1_e2);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && ok);
    rb_json_free(r);
    ++g_client_tests_passed;

    /* 9. merge_elements */
    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":17,\"nonce\":\"%s\",\"op\":\"merge_elements\",\"params\":{\"doc_handle\":%d,\"edge_ids\":[%d,%d,%d]}}",
                kTestNonce, doc_h, edge1, edge2, edge3);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && ok);
    assert(rb_json_as_int(rb_json_get(rb_json_get(r, "result"), "merged_element_id"), &merged_el) && merged_el > 0);
    assert(rb_json_get(rb_json_get(r, "result"), "end_ids")->count == 4);
    rb_json_free(r);
    ++g_client_tests_passed;

    /* 10. set_exclusion_link (set, reject reverse cycle, clear) */
    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":18,\"nonce\":\"%s\",\"op\":\"set_exclusion_link\",\"params\":{\"doc_handle\":%d,\"source_edge_id\":%d,\"target_edge_id\":%d}}",
                kTestNonce, doc_h, edge1, edge2);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && ok);
    assert(rb_json_as_int(rb_json_get(rb_json_get(r, "result"), "xlink_to_id"), &val) && val == edge2);
    rb_json_free(r);

    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":19,\"nonce\":\"%s\",\"op\":\"set_exclusion_link\",\"params\":{\"doc_handle\":%d,\"source_edge_id\":%d,\"target_edge_id\":%d}}",
                kTestNonce, doc_h, edge2, edge1);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && !ok);
    assert(strcmp(rb_json_as_string(rb_json_get(rb_json_get(r, "error"), "code")), "TOPOLOGY_ERROR") == 0);
    rb_json_free(r);

    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":20,\"nonce\":\"%s\",\"op\":\"set_exclusion_link\",\"params\":{\"doc_handle\":%d,\"source_edge_id\":%d,\"target_edge_id\":null}}",
                kTestNonce, doc_h, edge1);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && ok);
    assert(rb_json_as_int(rb_json_get(rb_json_get(r, "result"), "xlink_to_id"), &val) && val == 0);
    rb_json_free(r);
    ++g_client_tests_passed;

    /* 11. search_and_fetch_routes + snapshot_graph */
    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":21,\"nonce\":\"%s\",\"op\":\"search_and_fetch_routes\",\"params\":{\"doc_handle\":%d,\"end_ids\":[%d,%d]}}",
                kTestNonce, doc_h, v1_e2, v2_e2);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && ok);
    assert(rb_json_get(rb_json_get(r, "result"), "routes")->count == 2);
    assert(g_mock_search_calls == 2 && g_mock_fetch_calls == 2);
    rb_json_free(r);

    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":22,\"nonce\":\"%s\",\"op\":\"snapshot_graph\",\"params\":{\"doc_handle\":%d}}",
                kTestNonce, doc_h);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && ok);
    assert(rb_json_get(rb_json_get(r, "result"), "ends")->count == 8);
    assert(rb_json_get(rb_json_get(r, "result"), "edges")->count == 3);
    rb_json_free(r);
    ++g_client_tests_passed;

    /* 12. reset_elements (verifies askToReset == 0) */
    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":23,\"nonce\":\"%s\",\"op\":\"reset_elements\",\"params\":{\"doc_handle\":%d,\"element_ids\":[%d]}}",
                kTestNonce, doc_h, merged_el);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && ok);
    assert(g_mock_last_reset_ask == 0);
    assert(rb_json_as_int(rb_json_get(rb_json_get(r, "result"), "reset_count"), &val) && val == 1);
    assert(rb_json_get(rb_json_get(r, "result"), "selected_safety_elements_before")->count == 1);
    assert(rb_json_get(rb_json_get(r, "result"), "safety_elements_after")->count > 0);
    rb_json_free(r);
    ++g_client_tests_passed;

    /* 12b. Native bulk release-group detector command, no synthetic per-End writes */
    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":231,\"nonce\":\"%s\",\"op\":\"release_group_detectors\",\"params\":{\"doc_handle\":%d,\"action\":\"derive_from_detectors\",\"expected_selected_graphic_ids\":[]}}",
                kTestNonce, doc_h);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && ok);
    assert(g_mock_last_detector_selector &&
           strcmp(g_mock_last_detector_selector, "adjustRouteReleaseGroupsBasedOnInsulatedJointsAndAxleCounters:") == 0);
    rb_json_free(r);
    ++g_client_tests_passed;

    /* 13. delete_graphic */
    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":24,\"nonce\":\"%s\",\"op\":\"delete_graphic\",\"params\":{\"doc_handle\":%d,\"graphic_id\":%d}}",
                kTestNonce, doc_h, edge3);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && ok);
    rb_json_free(r);
    ++g_client_tests_passed;

    /* 14. save_as (fresh target succeeds; second save to same path refused!) */
    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":25,\"nonce\":\"%s\",\"op\":\"save_as\",\"params\":{\"doc_handle\":%d,\"target_path\":\"%s\"}}",
                kTestNonce, doc_h, save_esc);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && ok);
    assert(g_mock_archive_calls == 1);
    rb_json_free(r);

    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":26,\"nonce\":\"%s\",\"op\":\"save_as\",\"params\":{\"doc_handle\":%d,\"target_path\":\"%s\"}}",
                kTestNonce, doc_h, save_esc);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && !ok);
    assert(strcmp(rb_json_as_string(rb_json_get(rb_json_get(r, "error"), "code")), "PATH_POLICY_REJECTED") == 0);
    rb_json_free(r);
    ++g_client_tests_passed;

    /* 15. Modal alert interception inside RPC */
    g_mock_force_alert_on_open = 1;
    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":27,\"nonce\":\"%s\",\"op\":\"open_document\",\"params\":{\"file_path\":\"%s\"}}",
                kTestNonce, src_esc);
    r = rpc_call(pipe, req);
    g_mock_force_alert_on_open = 0;
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && !ok);
    assert(strcmp(rb_json_as_string(rb_json_get(rb_json_get(r, "error"), "code")), "MODAL_ALERT_BLOCKED") == 0);
    rb_json_free(r);
    ++g_client_tests_passed;

    /* 16. OpenStep NSException interception */
    g_mock_force_exception = 1;
    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":28,\"nonce\":\"%s\",\"op\":\"snapshot_graph\",\"params\":{\"doc_handle\":%d}}",
                kTestNonce, doc_h);
    r = rpc_call(pipe, req);
    g_mock_force_exception = 0;
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && !ok);
    assert(strcmp(rb_json_as_string(rb_json_get(rb_json_get(r, "error"), "code")), "OBJC_EXCEPTION") == 0);
    rb_json_free(r);
    ++g_client_tests_passed;

    /* 17. close_document (ask==0) + stale handle rejection */
    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":29,\"nonce\":\"%s\",\"op\":\"close_document\",\"params\":{\"doc_handle\":%d}}",
                kTestNonce, doc_h);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && ok);
    assert(g_mock_last_close_ask == 0);
    rb_json_free(r);

    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":30,\"nonce\":\"%s\",\"op\":\"snapshot_graph\",\"params\":{\"doc_handle\":%d}}",
                kTestNonce, doc_h);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && !ok);
    assert(strcmp(rb_json_as_string(rb_json_get(rb_json_get(r, "error"), "code")), "INVALID_HANDLE") == 0);
    rb_json_free(r);
    ++g_client_tests_passed;

    /* Reject an unbound OpenPowerNet attachment request before invoking original writers. */
    _snprintf_s(req, sizeof(req), _TRUNCATE,
                "{\"id\":31,\"nonce\":\"%s\",\"op\":\"native_opn_attachment_export\",\"params\":{}}",
                kTestNonce);
    r = rpc_call(pipe, req);
    assert(rb_json_as_bool(rb_json_get(r, "ok"), &ok) && !ok);
    assert(strcmp(rb_json_as_string(rb_json_get(rb_json_get(r, "error"), "code")), "INVALID_PARAMS") == 0);
    rb_json_free(r);
    ++g_client_tests_passed;

    CloseHandle(pipe);
    DeleteFileW(src_w);
    DeleteFileW(save_w);
    PostThreadMessageW(g_main_tid, WM_QUIT, 0, 0);
    return 0;
}

static DWORD WINAPI wrong_thread_proc(LPVOID unused)
{
    RbExecCtx ctx;
    (void)unused;
    memset(&ctx, 0, sizeof(ctx));
    ctx.op = RB_OP_HEALTH;
    execute_on_ui_thread(&ctx);
    return 99;
}

static int g_network_calls;
static int g_network_error;

static int WSAAPI mock_soap_socket(SOCKET socket, const struct sockaddr *address, int length)
{
    struct sockaddr_in local;
    assert(socket == 7 && length == (int)sizeof(local) && address->sa_family == AF_INET);
    memcpy(&local, address, sizeof(local));
    assert(loopback_address(&local) && local.sin_port == 123);
    ++g_network_calls;
    return 0;
}

static void WSAAPI mock_socket_error(int code)
{
    g_network_error = code;
}

static void assert_otd_loopback_only(void)
{
    struct sockaddr_in address = {0};
    struct sockaddr *as_socket_address = (struct sockaddr *)&address;
    int length = (int)sizeof(address);
    g_stock_bind = mock_soap_socket;
    g_stock_connect = mock_soap_socket;
    g_set_wsa_error = mock_socket_error;
    address.sin_family = AF_INET;
    address.sin_port = 123;
    assert(otd_bind_loopback(7, as_socket_address, length) == 0);
    assert(address.sin_addr.s_addr == INADDR_ANY);
    assert(otd_connect_loopback(7, as_socket_address, length) == SOCKET_ERROR);
    assert(g_network_error == WSAEACCES && g_network_calls == 1);
    address.sin_addr.S_un.S_un_b.s_b1 = 127;
    address.sin_addr.S_un.S_un_b.s_b4 = 1;
    assert(otd_connect_loopback(7, as_socket_address, length) == 0);
    address.sin_addr.S_un.S_un_b.s_b1 = 10;
    assert(otd_bind_loopback(7, as_socket_address, length) == SOCKET_ERROR);
    assert(otd_connect_loopback(7, as_socket_address, length) == SOCKET_ERROR);
    assert(g_network_calls == 2);
}

static void assert_worksheet_alignment(void)
{
    MockObj *doc = mock_new(MK_DOC), *canvas = mock_new(MK_DOCVIEW);
    RbWorksheetTransformSnapshot before = {0}, after;
    OtPoint first = {-19.0f, 62.5f}, second = {-21.0f, -37.5f};
    OtPoint targets[RB_MAX_BATCH_IDS];
    unsigned i;
    canvas->owner_doc = doc;
    doc->grid.x = 40;
    doc->grid.y = 25;
    before.count = 2;
    before.rows[0].model = mock_new(MK_ROUTE);
    before.rows[0].location.origin = first;
    before.rows[1].model = mock_new(MK_ROUTE);
    before.rows[1].location.origin = second;

    assert(worksheet_transform_alignment_targets(doc, canvas, NULL, &before, RB_TRANSFORM_ALIGN_ROW, targets));
    assert(targets[0].x == -19.0f && targets[0].y == 62.5f);
    assert(targets[1].x == -21.0f && targets[1].y == 62.5f);
    assert(worksheet_transform_alignment_targets(doc, canvas, NULL, &before, RB_TRANSFORM_ALIGN_COLUMN, targets));
    assert(targets[0].x == -19.0f && targets[0].y == 62.5f);
    assert(targets[1].x == -19.0f && targets[1].y == -37.5f);
    assert(worksheet_transform_alignment_targets(doc, canvas, NULL, &before, RB_TRANSFORM_SNAP_TO_GRID, targets));
    assert(targets[0].x == 0.0f && targets[0].y == 75.0f);
    assert(targets[1].x == -40.0f && targets[1].y == -25.0f);

    after = before;
    for (i = 0; i < after.count; ++i) after.rows[i].location.origin = targets[i];
    assert(worksheet_transform_alignment_readback(&before, &after, targets));
    after.rows[1].location.origin.x += 1.0f;
    assert(!worksheet_transform_alignment_readback(&before, &after, targets));
    doc->grid.x = 0;
    assert(!worksheet_transform_alignment_targets(doc, canvas, NULL, &before, RB_TRANSFORM_SNAP_TO_GRID, targets));
}

static void assert_worksheet_picture_target(void)
{
    RbWorksheetTransformRow row = {0};
    RbWorksheetCanvasRect target;
    OtPoint original = {180.0f, 90.0f};
    row.frame.x = -20.0f;
    row.frame.y = 31.0f;
    row.frame.width = 120.0f;
    row.frame.height = 80.0f;
    assert(worksheet_picture_target(RB_TRANSFORM_PICTURE_ORIGINAL_SIZE, &row, original, &target));
    assert(target.x == -20.0f && target.y == 31.0f && target.width == 180.0f && target.height == 90.0f);
    assert(worksheet_picture_target(RB_TRANSFORM_PICTURE_NATURAL_SIZE, &row, original, &target));
    assert(target.width == 120.0f && target.height == 60.0f);
    row.angle = 90.0f;
    assert(worksheet_picture_target(RB_TRANSFORM_PICTURE_ORIGINAL_SIZE, &row, original, &target));
    assert(target.width == 90.0f && target.height == 180.0f);
    row.angle = 270.0f;
    assert(worksheet_picture_target(RB_TRANSFORM_PICTURE_NATURAL_SIZE, &row, original, &target));
    assert(target.x == -20.0f && target.y == 31.0f && target.width == 40.0f && target.height == 80.0f);
    original.x = 0.0f;
    assert(!worksheet_picture_target(RB_TRANSFORM_PICTURE_ORIGINAL_SIZE, &row, original, &target));
    assert(!worksheet_picture_target(RB_TRANSFORM_PICTURE_NATURAL_SIZE, &row, original, &target));
}

int main(int argc, char **argv)
{
    HANDLE client;
    MSG msg;

    g_main_tid = GetCurrentThreadId();
    g_app = mock_new(MK_APP);
    g_controller = mock_new(MK_CONTROLLER);
    g_doc_list = mock_new(MK_ARRAY);
    g_lookup = mock_lookup;
    g_selector = mock_selector;
    g_objc_send = mock_send_trampoline;
    rb_exception_set_mock(mock_exception_invoke);
    rb_policy_init(&g_policy, kTestNonce, g_main_tid);
    g_status = 1;

    if (argc == 2 && strcmp(argv[1], "--unexpected-thread") == 0) {
        HANDLE bad_thread = CreateThread(NULL, 0, wrong_thread_proc, NULL, 0, NULL);
        assert(bad_thread != NULL);
        WaitForSingleObject(bad_thread, 5000);
        assert(!"Expected fail-stop with exit code 92 on non-UI thread");
        return 99;
    }

    assert_otd_loopback_only();
    assert_worksheet_alignment();
    assert_worksheet_picture_target();
    assert(start_dispatch_and_pipe(kTestNonce));
    client = CreateThread(NULL, 0, client_test_thread, NULL, 0, NULL);
    assert(client != NULL);
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    WaitForSingleObject(client, 10000);
    CloseHandle(client);
    rb_test_stop_pipe();
    assert(g_client_tests_passed == 19);
    printf("{\"adapter_tests\":%d,\"passed\":%d,\"allowlisted_ops\":%u,\"mock_only\":true,\"original_pe_execution\":false,\"gui_acceptance\":false}\n",
           g_client_tests_passed, g_client_tests_passed, rb_policy_allowlist_count());
    return 0;
}

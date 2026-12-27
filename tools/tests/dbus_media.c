// Independent client on the test bus. Keep the owner thread free to pump
// requests between send_request() and the first complete reply.
#include <dbus/dbus.h>
#include <stdint.h>
#include <string.h>

static DBusConnection *client;
static DBusPendingCall *pending;
static const char *service = "org.mpris.MediaPlayer2.TeyraFixture";
static const char *player = "org.mpris.MediaPlayer2.Player";
static const char *root = "/org/mpris/MediaPlayer2";
static char track[256];

int send_request(int scenario) {
    if (pending) return 0;
    if (!client) {
        client = dbus_bus_get_private(DBUS_BUS_SESSION, NULL);
        if (!client) return 0;
        dbus_connection_set_exit_on_disconnect(client, FALSE);
    }
    const char *property = scenario == 1 ? "Position" : "Metadata";
    const char *id = scenario == 6 ? "/stale" : track;
    const char *method;
    switch (scenario) {
        case 0: case 1: case 9: method = "Get"; break;
        case 2: case 3: case 4: case 7: case 11: case 12: method = "Seek"; break;
        case 10: method = "GetAll"; break;
        case 5: case 6: case 8: method = "SetPosition"; break;
        default: return 0;
    }
    const dbus_int64_t position = scenario == 11 ? INT64_MAX : scenario == 12 ? INT64_MIN :
        scenario == 2 ? 2500000 : scenario == 3 ? -10000000 :
        scenario == 4 ? 30000000 : scenario == 8 ? -1 : 6750000;
    DBusMessage *call = dbus_message_new_method_call(service, root,
        (scenario == 10 || strcmp(method, "Get") == 0) ? DBUS_INTERFACE_PROPERTIES : player, method);
    if (!call) return 0;
    int ok;
    if (scenario == 10) {
        ok = dbus_message_append_args(call, DBUS_TYPE_STRING, &player, DBUS_TYPE_INVALID);
    } else if (strcmp(method, "Get") == 0) {
        ok = dbus_message_append_args(call, DBUS_TYPE_STRING, &player, DBUS_TYPE_STRING,
                                      &property, DBUS_TYPE_INVALID);
    } else if (scenario == 7) {
        // A mistyped command must get a protocol error instead of timing out.
        ok = dbus_message_append_args(call, DBUS_TYPE_STRING, &property, DBUS_TYPE_INVALID);
    } else if (strcmp(method, "Seek") == 0) {
        ok = dbus_message_append_args(call, DBUS_TYPE_INT64, &position, DBUS_TYPE_INVALID);
    } else {
        ok = *id && dbus_message_append_args(call, DBUS_TYPE_OBJECT_PATH, &id, DBUS_TYPE_INT64,
                                             &position, DBUS_TYPE_INVALID);
    }
    if (ok) ok = dbus_connection_send_with_reply(client, call, &pending, 3000);
    dbus_message_unref(call);
    if (ok) dbus_connection_flush(client);
    return ok && pending;
}

static int property_ok(DBusMessage *reply, int scenario) {
    DBusMessageIter item, value;
    if (!dbus_message_has_signature(reply, "v") || !dbus_message_iter_init(reply, &item)) return 0;
    dbus_message_iter_recurse(&item, &value);
    if (scenario == 1) {
        dbus_int64_t position;
        if (dbus_message_iter_get_arg_type(&value) != DBUS_TYPE_INT64) return 0;
        dbus_message_iter_get_basic(&value, &position);
        return position == 4000000;
    }
    if (dbus_message_iter_get_arg_type(&value) != DBUS_TYPE_ARRAY) return 0;
    DBusMessageIter entry;
    dbus_message_iter_recurse(&value, &entry);
    while (dbus_message_iter_get_arg_type(&entry) == DBUS_TYPE_DICT_ENTRY) {
        DBusMessageIter key, field;
        dbus_message_iter_recurse(&entry, &key);
        if (dbus_message_iter_get_arg_type(&key) != DBUS_TYPE_STRING) return 0;
        const char *name;
        dbus_message_iter_get_basic(&key, &name);
        if (!strcmp(name, "mpris:trackid")) {
            if (!dbus_message_iter_next(&key) || dbus_message_iter_get_arg_type(&key) != DBUS_TYPE_VARIANT) return 0;
            dbus_message_iter_recurse(&key, &field);
            if (dbus_message_iter_get_arg_type(&field) != DBUS_TYPE_OBJECT_PATH) return 0;
            const char *id;
            dbus_message_iter_get_basic(&field, &id);
            if (scenario == 9) return track[0] && strcmp(track, id) != 0;
            if (track[0]) return !strcmp(track, id);
            if (strlen(id) >= sizeof(track)) return 0;
            strcpy(track, id);
            return 1;
        }
        dbus_message_iter_next(&entry);
    }
    return 0;
}

int poll_reply(int scenario) {
    if (!pending || !dbus_connection_read_write_dispatch(client, 4)) return -1;
    if (!dbus_pending_call_get_completed(pending)) return 0;
    DBusMessage *reply = dbus_pending_call_steal_reply(pending);
    dbus_pending_call_unref(pending);
    pending = NULL;
    if (!reply) return -1;
    int ok = dbus_message_get_type(reply) == DBUS_MESSAGE_TYPE_METHOD_RETURN;
    if (scenario == 7) ok = dbus_message_is_error(reply, DBUS_ERROR_INVALID_ARGS);
    else if (scenario == 10) ok = ok && dbus_message_has_signature(reply, "a{sv}");
    else if (scenario == 0 || scenario == 1 || scenario == 9) ok = ok && property_ok(reply, scenario);
    else ok = ok && dbus_message_has_signature(reply, "");
    dbus_message_unref(reply);
    return ok ? 1 : -1;
}

void stop_client(void) {
    if (pending) {
        dbus_pending_call_cancel(pending);
        dbus_pending_call_unref(pending);
        pending = NULL;
    }
    if (client) {
        dbus_connection_close(client);
        dbus_connection_unref(client);
        client = NULL;
    }
    track[0] = 0;
}

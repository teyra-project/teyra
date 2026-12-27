// A session-local service. Only dbus-run-session starts this test.
#include <dbus/dbus.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define SERVICE "org.freedesktop.Notifications"
#define OBJECT "/org/freedesktop/Notifications"

_Static_assert(sizeof(DBusMessageIter) <= 128, "increase the SDK iterator storage");
_Static_assert(sizeof(DBusError) <= 64, "increase the SDK error storage");

static void send_message(DBusConnection *bus, DBusMessage *message) {
    assert(dbus_connection_send(bus, message, NULL));
    dbus_message_unref(message);
}

static void check_notify(DBusMessage *request, unsigned int number) {
    assert(dbus_message_has_signature(request, "susssasa{sv}i"));
    DBusMessageIter fields, array;
    assert(dbus_message_iter_init(request, &fields));
    assert(dbus_message_iter_next(&fields));
    dbus_uint32_t previous;
    dbus_message_iter_get_basic(&fields, &previous);
    assert(previous == (number == 2 ? 73 : 0));
    for (int i = 0; i < 4; ++i) assert(dbus_message_iter_next(&fields));
    dbus_message_iter_recurse(&fields, &array);
    const char *expected[] = {"default", "Open", "retry", "retry"};
    for (int i = 0; i < 4; ++i) {
        const char *action;
        assert(dbus_message_iter_get_arg_type(&array) == DBUS_TYPE_STRING);
        dbus_message_iter_get_basic(&array, &action);
        assert(strcmp(action, expected[i]) == 0);
        assert(!!dbus_message_iter_next(&array) == (i < 3));
    }
    assert(dbus_message_iter_next(&fields));
    dbus_message_iter_recurse(&fields, &array);
    assert(dbus_message_iter_get_arg_type(&array) == DBUS_TYPE_INVALID);
    assert(dbus_message_iter_next(&fields));
    dbus_int32_t timeout;
    dbus_message_iter_get_basic(&fields, &timeout);
    assert(timeout == -1);
}

#define GEO "org.freedesktop.GeoClue2"
#define CLIENT "org.freedesktop.GeoClue2.Client"
#define CLIENT_PATH "/org/freedesktop/GeoClue2/Client/42"
#define LOCATION_PATH "/org/freedesktop/GeoClue2/Location/123"
#define PROPERTIES "org.freedesktop.DBus.Properties"
#define LAUNCHER "com.canonical.Unity.LauncherEntry"

static void check_launcher(DBusMessage *update, int number) {
    assert(dbus_message_has_signature(update, "sa{sv}"));
    DBusMessageIter top, fields;
    assert(dbus_message_iter_init(update, &top));
    const char *desktop;
    dbus_message_iter_get_basic(&top, &desktop);
    assert(!strcmp(desktop, "application://demo.desktop"));
    assert(dbus_message_iter_next(&top));
    dbus_message_iter_recurse(&top, &fields);
    int seen = 0;
    while (dbus_message_iter_get_arg_type(&fields) == DBUS_TYPE_DICT_ENTRY) {
        DBusMessageIter item, value;
        const char *name;
        dbus_message_iter_recurse(&fields, &item);
        dbus_message_iter_get_basic(&item, &name);
        assert(dbus_message_iter_next(&item));
        dbus_message_iter_recurse(&item, &value);
        if (!strcmp(name, "count")) {
            dbus_int64_t count;
            assert(dbus_message_iter_get_arg_type(&value) == DBUS_TYPE_INT64);
            dbus_message_iter_get_basic(&value, &count);
            assert(count == (number == 1 ? 12 : 0));
            seen |= 1;
        } else if (!strcmp(name, "count-visible")) {
            dbus_bool_t visible;
            assert(dbus_message_iter_get_arg_type(&value) == DBUS_TYPE_BOOLEAN);
            dbus_message_iter_get_basic(&value, &visible);
            assert(!!visible == (number == 1));
            seen |= 2;
        }
        if (!dbus_message_iter_next(&fields)) break;
    }
    assert(seen == 3);
}

static void geo_request(DBusConnection *bus, DBusMessage *request, unsigned int *stops) {
    DBusMessage *reply = dbus_message_new_method_return(request);
    if (dbus_message_is_method_call(request, GEO ".Manager", "GetClient")) {
        const char *client = CLIENT_PATH;
        assert(dbus_message_append_args(reply, DBUS_TYPE_OBJECT_PATH, &client, DBUS_TYPE_INVALID));
    } else if (dbus_message_is_method_call(request, PROPERTIES, "Set")) {
        assert(dbus_message_has_signature(request, "ssv"));
        DBusMessageIter iter, variant;
        assert(dbus_message_iter_init(request, &iter));
        assert(dbus_message_iter_next(&iter));
        const char *property;
        dbus_message_iter_get_basic(&iter, &property);
        assert(dbus_message_iter_next(&iter));
        dbus_message_iter_recurse(&iter, &variant);
        if (!strcmp(property, "DesktopId")) {
            const char *desktop;
            assert(dbus_message_iter_get_arg_type(&variant) == DBUS_TYPE_STRING);
            dbus_message_iter_get_basic(&variant, &desktop);
            assert(*desktop);
        } else {
            assert(dbus_message_iter_get_arg_type(&variant) == DBUS_TYPE_UINT32);
        }
    } else if (dbus_message_is_method_call(request, CLIENT, "Start")) {
        const char *old = "/", *path = LOCATION_PATH;
        DBusMessage *changed = dbus_message_new_signal(CLIENT_PATH, CLIENT, "LocationUpdated");
        assert(dbus_message_append_args(changed, DBUS_TYPE_OBJECT_PATH, &old,
            DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_INVALID));
        send_message(bus, changed);
    } else if (dbus_message_is_method_call(request, PROPERTIES, "Get")) {
        const char *iface, *key;
        assert(dbus_message_get_args(request, NULL, DBUS_TYPE_STRING, &iface,
            DBUS_TYPE_STRING, &key, DBUS_TYPE_INVALID));
        assert(!strcmp(iface, GEO ".Location"));
        DBusMessageIter top, value, stamp;
        dbus_message_iter_init_append(reply, &top);
        if (!strcmp(key, "Timestamp")) {
            dbus_uint64_t seconds = 1700000000, microseconds = *stops == 0 ? 456789 : 1000000;
            assert(dbus_message_iter_open_container(&top, DBUS_TYPE_VARIANT, "(tt)", &value));
            assert(dbus_message_iter_open_container(&value, DBUS_TYPE_STRUCT, NULL, &stamp));
            assert(dbus_message_iter_append_basic(&stamp, DBUS_TYPE_UINT64, &seconds));
            assert(dbus_message_iter_append_basic(&stamp, DBUS_TYPE_UINT64, &microseconds));
            assert(dbus_message_iter_close_container(&value, &stamp));
        } else {
            double number = !strcmp(key, "Latitude") ? -11.5 : !strcmp(key, "Longitude") ? 36.25 : 7.0;
            assert(dbus_message_iter_open_container(&top, DBUS_TYPE_VARIANT, "d", &value));
            assert(dbus_message_iter_append_basic(&value, DBUS_TYPE_DOUBLE, &number));
        }
        assert(dbus_message_iter_close_container(&top, &value));
    } else {
        assert(dbus_message_is_method_call(request, CLIENT, "Stop"));
        ++*stops;
    }
    send_message(bus, reply);
    dbus_connection_flush(bus);
}

static void bluez_request(DBusConnection *bus, DBusMessage *request, unsigned int index) {
    const unsigned char expected[] = { 0, 0x80, 0xff };
    DBusMessage *reply;
    if (index <= 2) {
        assert(dbus_message_is_method_call(request, PROPERTIES, "GetAll"));
        assert(dbus_message_has_path(request, "/org/bluez/hci0"));
        const char *iface;
        assert(dbus_message_get_args(request, NULL, DBUS_TYPE_STRING, &iface, DBUS_TYPE_INVALID));
        assert(!strcmp(iface, "org.bluez.Adapter1"));
        if (index == 1) {
            reply = dbus_message_new_error(request, DBUS_ERROR_UNKNOWN_OBJECT, "Adapter absent");
        } else {
            reply = dbus_message_new_method_return(request);
            DBusMessageIter root, props;
            dbus_message_iter_init_append(reply, &root);
            assert(dbus_message_iter_open_container(&root, DBUS_TYPE_ARRAY, "{sv}", &props));
            assert(dbus_message_iter_close_container(&root, &props));
        }
    } else {
        assert(dbus_message_has_path(request, "/org/bluez/hci0/dev_test/char1"));
        assert(dbus_message_has_interface(request, "org.bluez.GattCharacteristic1"));
        reply = dbus_message_new_method_return(request);
        if (index == 5) {
            assert(dbus_message_has_member(request, "WriteValue"));
            assert(dbus_message_has_signature(request, "aya{sv}"));
            DBusMessageIter root, child;
            assert(dbus_message_iter_init(request, &root));
            dbus_message_iter_recurse(&root, &child);
            unsigned char *data;
            int size;
            dbus_message_iter_get_fixed_array(&child, &data, &size);
            assert(size == 3 && !memcmp(data, expected, 3));
        } else {
            assert(dbus_message_has_member(request, "ReadValue"));
            assert(dbus_message_has_signature(request, "a{sv}"));
            if (index == 3) {
                const unsigned char *values = expected;
                assert(dbus_message_append_args(reply, DBUS_TYPE_ARRAY, DBUS_TYPE_BYTE, &values, 3,
                                                DBUS_TYPE_INVALID));
            } else {
                const dbus_uint32_t other[] = { 42 };
                const dbus_uint32_t *values = other;
                assert(dbus_message_append_args(reply, DBUS_TYPE_ARRAY, DBUS_TYPE_UINT32, &values, 1,
                                                DBUS_TYPE_INVALID));
            }
        }
    }
    send_message(bus, reply);
    dbus_connection_flush(bus);
}

int main(void) {
    _Static_assert(sizeof(DBusMessageIter) <= 128, "DBusMessageIter needs more storage");
    DBusConnection *bus = dbus_bus_get_private(DBUS_BUS_SESSION, NULL);
    assert(bus);
    assert(dbus_bus_request_name(bus, SERVICE, DBUS_NAME_FLAG_DO_NOT_QUEUE, NULL)
        == DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER);
    assert(dbus_bus_request_name(bus, GEO, DBUS_NAME_FLAG_DO_NOT_QUEUE, NULL)
        == DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER);
    assert(dbus_bus_request_name(bus, "org.bluez", DBUS_NAME_FLAG_DO_NOT_QUEUE, NULL)
        == DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER);
    dbus_bus_add_match(bus, "type='signal',interface='" LAUNCHER "',member='Update'", NULL);
    dbus_connection_flush(bus);
    puts("ready");
    fflush(stdout);
    unsigned int count = 0;
    dbus_uint32_t id = 73;
    unsigned int updates = 0, stops = 0, bluez = 0;
    while (count < 4 || updates < 2 || stops < 2 || bluez < 5) {
        assert(dbus_connection_read_write(bus, 1000));
        DBusMessage *request = dbus_connection_pop_message(bus);
        if (!request) continue;
        if (dbus_message_is_signal(request, LAUNCHER, "Update")) {
            check_launcher(request, ++updates);
        }
        if (dbus_message_get_type(request) != DBUS_MESSAGE_TYPE_METHOD_CALL) {
            dbus_message_unref(request);
            continue;
        }

        if (dbus_message_has_destination(request, "org.bluez")) {
            bluez_request(bus, request, ++bluez);
            dbus_message_unref(request);
            continue;
        }
        if (dbus_message_has_destination(request, GEO)) {
            geo_request(bus, request, &stops);
            dbus_message_unref(request);
            continue;
        }
        ++count;
        assert(dbus_message_has_path(request, OBJECT));
        DBusMessage *reply = dbus_message_new_method_return(request);
        if (count == 3) {
            assert(dbus_message_is_method_call(request, SERVICE, "CloseNotification"));
            dbus_uint32_t withdrawn = 0;
            assert(dbus_message_get_args(request, NULL, DBUS_TYPE_UINT32, &withdrawn, DBUS_TYPE_INVALID));
            assert(withdrawn == id);
            dbus_uint32_t reason = 3;
            DBusMessage *signal = dbus_message_new_signal(OBJECT, SERVICE, "NotificationClosed");
            assert(dbus_message_append_args(signal, DBUS_TYPE_UINT32, &id,
                DBUS_TYPE_UINT32, &reason, DBUS_TYPE_INVALID));
            send_message(bus, signal);
        } else {
            assert(dbus_message_is_method_call(request, SERVICE, "Notify"));
            check_notify(request, count);
            if (count == 2) {
                const char *key = "retry";
                // An incomplete event must not consume the valid event after it.
                DBusMessage *empty = dbus_message_new_signal(OBJECT, SERVICE, "ActionInvoked");
                send_message(bus, empty);
                DBusMessage *signal = dbus_message_new_signal(OBJECT, SERVICE, "ActionInvoked");
                assert(dbus_message_append_args(signal, DBUS_TYPE_UINT32, &id,
                    DBUS_TYPE_STRING, &key, DBUS_TYPE_INVALID));
                send_message(bus, signal);
            }
            if (count == 4) {
                const char *text = "not an id";
                assert(dbus_message_append_args(reply, DBUS_TYPE_STRING, &text, DBUS_TYPE_INVALID));
            } else {
                assert(dbus_message_append_args(reply, DBUS_TYPE_UINT32, &id, DBUS_TYPE_INVALID));
            }
        }
        dbus_message_unref(request);
        send_message(bus, reply);
        dbus_connection_flush(bus);
    }
    dbus_connection_close(bus);
    dbus_connection_unref(bus);
    return 0;
}

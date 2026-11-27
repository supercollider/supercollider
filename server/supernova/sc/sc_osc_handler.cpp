//  osc handler for supercollider-style communication, implementation
//  Copyright (C) 2009, 2010 Tim Blechmann
//
//  This program is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License as published by
//  the Free Software Foundation; either version 2 of the License, or
//  (at your option) any later version.
//
//  This program is distributed in the hope that it will be useful,
//  but WITHOUT ANY WARRANTY; without even the implied warranty of
//  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
//  GNU General Public License for more details.
//
//  You should have received a copy of the GNU General Public License
//  along with this program; see the file COPYING.  If not, write to
//  the Free Software Foundation, Inc., 59 Temple Place - Suite 330,
//  Boston, MA 02111-1307, USA.

// AppleClang workaround
#if defined(__apple_build_version__) && __apple_build_version__ > 10000000
#    define BOOST_ASIO_HAS_STD_STRING_VIEW 1
#endif

// libc++ workaround
#if defined(_LIBCPP_VERSION) && _LIBCPP_VERSION >= 7000 && _LIBCPP_VERSION < 9000
#    define BOOST_ASIO_HAS_STD_STRING_VIEW 1
#endif

#include <boost/asio/read.hpp>

#include "osc/OscOutboundPacketStream.h"
#include "osc/OscPrintReceivedElements.h"

#include "sc_msg_iter.h"
#include "sc_osc_handler.hpp"
#include "../server/server.hpp"
#include "utilities/sized_array.hpp"
#include "../../common/SC_ServerProgramOptions.hpp"

#include "SC_OSC_Commands.h"
#include "SC_Version.hpp"
#include "SC_FifoMsg.h"

#include <algorithm>
#include <cassert>
#include <iostream>

#ifdef _WIN32
#    include "malloc.h" // for alloca
#endif

using namespace std::placeholders;

namespace nova {

using nova::detail::endpoint_ptr;
using nova::detail::nova_endpoint;

namespace {

// max. UDP payload size = 65535 - 8 (UDP header) - 20 (IPv4 header) = 65507
// -> round down to a multiple of 16 -> 65504
constexpr size_t max_udp_payload_size = 65504;

int32_t last_generated = 0;

server_node* find_node(int32_t target_id) {
    if (target_id == -1)
        target_id = last_generated;

    server_node* node = instance->find_node(target_id);

    if (node == nullptr)
        log_printf("node not found: %d\n", target_id);

    return node;
}

abstract_group* find_group(int32_t target_id) {
    if (target_id == -1)
        target_id = last_generated;

    abstract_group* node = instance->find_group(target_id);

    if (node == nullptr)
        log("node not found or not a group\n");
    return node;
}

bool check_node_id(int node_id) {
    if (!instance->node_id_available(node_id)) {
        log_printf("node id %d already in use\n", node_id);
        return false;
    }
    return true;
}

void fill_notification(const server_node* node, osc::OutboundPacketStream& p) {
    p << node->id();

    /* parent */
    const abstract_group* parent_node = node->get_parent();
    assert(parent_node);
    p << parent_node->id();

    /* previous/next */
    if (parent_node->is_parallel())
        p << -2 << -2; /* we are in a parallel group, so we have no notion of previous/next */
    else {
        const server_node* prev_node = node->previous_node();
        if (prev_node)
            p << prev_node->id();
        else
            p << -1;

        const server_node* next_node = node->next_node();
        if (next_node)
            p << next_node->id();
        else
            p << -1;
    }

    /* is_synth, head, tail */
    if (node->is_synth())
        p << 0;
    else {
        const abstract_group* node_group = static_cast<const abstract_group*>(node);
        p << 1;

        if (node_group->is_parallel())
            p << -2 << -2;
        else {
            const group* node_real_group = static_cast<const group*>(node_group);
            if (node_real_group->empty())
                p << -1 << -1;
            else
                p << node_real_group->head_node()->id() << node_real_group->tail_node()->id();
        }
    }

    p << osc::EndMessage;
}

spin_lock system_callback_allocator_lock;

struct movable_string {
    /** allocate new string, only allowed to be called from the rt context */
    explicit movable_string(std::string_view str) {
        char* data = (char*)system_callback::allocate(str.size() + 1); // make space for null-terminator
        memcpy(data, str.data(), str.size());
        data[str.size()] = '\0';

        data_ = data;
        size_ = str.size();
    }

    movable_string(movable_string const& rhs) = delete;
    movable_string operator=(movable_string const& rhs) = delete;

    movable_string(movable_string&& rhs) noexcept {
        data_ = rhs.data_;
        size_ = rhs.size_;
        rhs.data_ = nullptr;
        rhs.size_ = 0;
    }

    movable_string& operator=(movable_string&& rhs) noexcept {
        if (&rhs != this) {
            if (data_)
                system_callback::deallocate(data_);

            data_ = rhs.data_;
            size_ = rhs.size_;

            rhs.data_ = nullptr;
            rhs.size_ = 0;
        }
        return *this;
    }

    ~movable_string() {
        if (data_) {
            system_callback::deallocate(data_);
            data_ = nullptr;
        }
        size_ = 0;
    }

    const char* c_str() const { return data_; }

    size_t size() const { return size_; }

private:
    char* data_ = nullptr;
    size_t size_ = 0;
};

template <typename T> struct movable_array {
    /** allocate new array, only allowed to be called from the rt context */
    movable_array(const T* data, size_t size): size_(size) {
        data_ = (T*)system_callback::allocate(size * sizeof(T));
        std::copy(data, data + size, data_);
    }

    movable_array& operator=(movable_array const& rhs) = delete;
    movable_array(movable_array const& rhs) = delete;

    movable_array(movable_array&& rhs) noexcept: data_(rhs.data_), size_(rhs.size_) {
        rhs.data_ = nullptr;
        rhs.size_ = 0;
    }

    movable_array& operator=(movable_array&& rhs) noexcept {
        if (&rhs != this) {
            if (data_)
                system_callback::deallocate(data_);

            data_ = rhs.data_;
            size_ = rhs.size_;

            rhs.data_ = nullptr;
            rhs.size_ = 0;
        }
        return *this;
    }

    ~movable_array() {
        if (data_) {
            system_callback::deallocate(data_);
            data_ = nullptr;
        }
        size_ = 0;
    }

    const T* data() const { return data_; }

    const T& operator[](size_t index) const {
        assert(index < size_);
        return data_[index];
    }

    size_t size() const { return size_; }

private:
    T* data_;
    size_t size_ = 0;
};

template <typename T> static inline void consume(T&& object) {
    T sink(std::forward<T>(object)); // move object here (and destroy)
}

template <typename... Args> void send_done_message(endpoint_ptr const& endpoint, const char* cmd, Args const&... args) {
    if (endpoint) {
        std::array<char, 1024> buffer;
        osc::OutboundPacketStream p(buffer.data(), buffer.size());
        p << osc::BeginMessage("/done") << cmd;
        (p << ... << args) << osc::EndMessage;

        endpoint->send(p.Data(), p.Size());
    }
}

template <typename... Args> void send_fail_message(endpoint_ptr const& endpoint, const char* cmd, Args const&... args) {
    if (endpoint) {
        std::array<char, 8192> buffer;
        osc::OutboundPacketStream p(buffer.data(), buffer.size());
        p << osc::BeginMessage("/fail") << cmd;
        (p << ... << args) << osc::EndMessage;

        endpoint->send(p.Data(), p.Size());
    }
}

/** functor for scheduling callbacks from the audio thread (= RT) to the system thread or IO thread (= NRT).
 *  @see system_callback for more details.
 */
template <typename Functor> struct fn_system_callback : public system_callback {
    fn_system_callback(Functor const& fn): fn_(fn) {}

    fn_system_callback(Functor&& fn): fn_(std::move(fn)) {}

    void run() override { fn_(); }

    Functor fn_;
};

/** functor for scheduling callbacks from the system thread or IO thread (= NRT) to the audio thread (= RT).
 *  @see audio_sync_callback for more details.
 */
template <typename Functor> struct fn_sync_callback : public audio_sync_callback {
    fn_sync_callback(Functor const& fn): fn_(fn) {}

    fn_sync_callback(Functor&& fn): fn_(std::move(fn)) {}

    void run() override { fn_(); }

    Functor fn_;
};

/** helper class for dispatching real-time and non real-time osc command callbacks
 *
 *  uses template specialization to avoid unnecessary callback rescheduling in NRT mode
 */
template <typename DerivedClass> struct cmd_dispatcher_base {
    /** free one or more (movable) objects on the RT thread */
    template <typename... T> static void free_in_rt_thread(T&&... objects) {
        DerivedClass::fire_rt_callback([objects = std::make_tuple(std::forward<T>(objects)...)]() mutable {
            std::apply([](auto&... elems) { (consume(std::move(elems)), ...); }, objects);
        });
    }

    /** @note `cmd` must be a string constant! */
    static void fire_done_message(endpoint_ptr const& endpoint, const char* cmd, osc::int32 index) {
        if (endpoint) {
            DerivedClass::fire_io_callback([=]() { send_done_message(endpoint, cmd, index); });
        }
    }

    static void fire_message(endpoint_ptr const& endpoint, movable_array<char>&& message) {
        if (endpoint) {
            DerivedClass::fire_io_callback([=, message = std::move(message)]() mutable {
                endpoint->send(message.data(), message.size());

                DerivedClass::fire_rt_callback(
                    [=, message = std::move(message)]() mutable { consume(std::move(message)); });
            });
        }
    }
};

template <bool realtime> struct cmd_dispatcher : public cmd_dispatcher_base<cmd_dispatcher<realtime>> {
    template <typename Functor> static void fire_system_callback(Functor&& f) {
        // NOTE: fn_system_callback overrides operator new.
        instance->add_system_callback(new fn_system_callback(std::forward<Functor>(f)));
    }

    template <typename Functor> static void fire_io_callback(Functor&& f) {
        // NOTE: fn_system_callback overrides operator new.
        instance->add_io_callback(new fn_system_callback(std::forward<Functor>(f)));
    }

    template <typename Functor> static void fire_rt_callback(Functor&& f) {
        // NOTE: fn_sync_callback overrides operator new.
        instance->add_sync_callback(new fn_sync_callback(std::forward<Functor>(f)));
    }
};

/** template specialization for NRT mode */
template <> struct cmd_dispatcher<false> : public cmd_dispatcher_base<cmd_dispatcher<false>> {
    template <typename Functor> static void fire_system_callback(Functor&& f) { f(); }

    template <typename Functor> static void fire_rt_callback(Functor&& f) { f(); }

    template <typename Functor> static void fire_io_callback(Functor&& f) { f(); }
};

template <typename... Args>
void report_failure(endpoint_ptr const& endpoint, std::exception const& error, const char* command, Args&&... args) {
    std::cout << command << ": " << error.what() << std::endl;
    send_fail_message(endpoint, command, error.what(), std::forward<Args>(args)...);
}

void fire_wrong_argument_exception(const char* cmd) {
    throw std::runtime_error("wrong arguments for " + std::string(cmd));
}

} /* namespace */

namespace detail {
using nova::log;

void udp_endpoint::send(const char* data, size_t length) {
    instance->sc_notify_observers::send_udp(data, length, endpoint_);
}

bool udp_endpoint::match(nova_endpoint const& other) const {
    if (auto ep = dynamic_cast<const udp_endpoint*>(&other)) {
        return *this == *ep;
    }
    return false;
}


std::pair<sc_notify_observers::error_code, int> sc_notify_observers::add_observer(endpoint_ptr const& ep,
                                                                                  int client_id) {
    auto it =
        std::find_if(observers_.begin(), observers_.end(), [&ep](const auto& o) { return o.endpoint->match(*ep); });
    if (it != observers_.end())
        return { already_registered, -1 };

    if (observers_.size() >= max_num_observers_)
        return { too_many_users, -1 };

    if (client_id >= 0) {
        auto it2 = std::find(available_client_ids_.begin(), available_client_ids_.end(), client_id);
        if (it2 != available_client_ids_.end()) {
            // take requested ID
            available_client_ids_.erase(it2);
        } else {
            // requested ID not available -> pick free ID
            assert(!available_client_ids_.empty());
            client_id = available_client_ids_.front();
            available_client_ids_.pop_front();
        }
    } else {
        // no client ID requested -> pick free ID.
        assert(!available_client_ids_.empty());
        client_id = available_client_ids_.front();
        available_client_ids_.pop_front();
    }

    observers_.push_back(observer { ep, client_id });

    assert(observers_.size() + available_client_ids_.size() == max_num_observers_);

    return { no_error, client_id };
}

sc_notify_observers::error_code sc_notify_observers::remove_observer(endpoint_ptr const& ep) {
    auto it =
        std::find_if(observers_.begin(), observers_.end(), [&ep](const auto& o) { return o.endpoint->match(*ep); });
    if (it == observers_.end())
        return not_registered;

    // return client ID
    available_client_ids_.push_back(it->client_id);
    // remove observer
    observers_.erase(it);

    assert(observers_.size() + available_client_ids_.size() == max_num_observers_);

    return no_error;
}

const char* sc_notify_observers::error_string(error_code error) {
    switch (error) {
    case no_error:
        return "";

    case already_registered:
        return "already registered";

    case not_registered:
        return "not registered";

    case too_many_users:
        return "too many users";

    default:
        assert(false);
        return "nknown error";
    }
}

void sc_notify_observers::notify(const char* address_pattern, const server_node* node) const {
    std::array<char, 128> buffer; // 128 byte should be enough
    osc::OutboundPacketStream p(buffer.data(), buffer.size());
    p << osc::BeginMessage(address_pattern);
    fill_notification(node, p);

    movable_array<char> message(p.Data(), p.Size());

    cmd_dispatcher<true>::fire_io_callback([message = std::move(message)]() mutable {
        instance->send_notification(message.data(), message.size());

        cmd_dispatcher<true>::fire_rt_callback(
            [message = std::move(message)]() mutable { consume(std::move(message)); });
    });
}

void fire_trigger(int32_t node_id, int32_t trigger_id, float value) {
    std::array<char, 128> buffer; // 128 byte should be enough
    osc::OutboundPacketStream p(buffer.data(), buffer.size());
    p << osc::BeginMessage("/tr") << osc::int32(node_id) << osc::int32(trigger_id) << value << osc::EndMessage;

    instance->send_notification(p.Data(), p.Size());
}

void sc_notify_observers::send_trigger(int32_t node_id, int32_t trigger_id, float value) {
    // called from rt helper threads, so we need to lock the memory pool (for system_callback allocation)
    spin_lock::scoped_lock lock(system_callback_allocator_lock);
    cmd_dispatcher<true>::fire_io_callback([=]() { fire_trigger(node_id, trigger_id, value); });
}

void sc_notify_observers::send_node_reply(int32_t node_id, int reply_id, const char* command_name, int argument_count,
                                          const float* values) {
    // called from rt helper threads, so we need to lock the memory pool
    spin_lock::scoped_lock lock(system_callback_allocator_lock);
    movable_string cmd(command_name);
    movable_array<float> value_array(values, argument_count);

    cmd_dispatcher<true>::fire_io_callback([=, value_array = std::move(value_array), cmd = std::move(cmd)]() mutable {
        const size_t pattern_size = cmd.size() + 4; // include padding
        // include typetags, ',' tag and padding!
        const size_t arg_size = 2 * (sizeof(osc::int32) + 1) + value_array.size() * (sizeof(float) + 1) + 8;
        const size_t buffer_size = pattern_size + arg_size;
        const size_t max_stack_size = 2048;

        char* buffer = (buffer_size > max_stack_size) ? (char*)malloc(buffer_size) : (char*)alloca(buffer_size);

        try {
            osc::OutboundPacketStream p(buffer, buffer_size);
            p << osc::BeginMessage(cmd.c_str()) << osc::int32(node_id) << osc::int32(reply_id);

            for (int i = 0; i != value_array.size(); ++i)
                p << value_array[i];

            p << osc::EndMessage;

            instance->send_notification(p.Data(), p.Size());
        } catch (...) {}

        cmd_dispatcher<true>::free_in_rt_thread(std::move(value_array), std::move(cmd));

        if (buffer_size > max_stack_size)
            free(buffer);
    });
}

void sc_notify_observers::send_notification(const char* data, size_t length) {
    for (auto& [ep, id] : observers_)
        ep->send(data, length);
}

void sc_notify_observers::send_udp(const char* data, size_t size, udp::endpoint const& receiver) {
    std::lock_guard<std::mutex> lock(udp_mutex);
    sc_notify_observers::udp_socket.send_to(boost::asio::buffer(data, size), receiver);
}

void sc_scheduled_bundles::bundle_node::run() {
    typedef osc::ReceivedBundleElement bundle_element;
    typedef osc::ReceivedBundle received_bundle;
    typedef osc::ReceivedMessage ReceivedMessage;

    bundle_element element(data_);

    if (element.IsBundle()) {
        received_bundle bundle(element);
        if (instance->non_rt)
            instance->handle_bundle<false>(bundle, endpoint_);
        else
            instance->handle_bundle<true>(bundle, endpoint_);
    } else {
        ReceivedMessage message(element);
        if (instance->non_rt)
            instance->handle_message<false>(message, element.Size(), endpoint_);
        else
            instance->handle_message<true>(message, element.Size(), endpoint_);
    }
}

void sc_scheduled_bundles::insert_bundle(time_tag const& timeout, const char* data, size_t length,
                                         endpoint_ptr const& endpoint) {
    /* allocate chunk from realtime pool */
    void* chunk = rt_pool.malloc(sizeof(bundle_node) + length + 4);
    bundle_node* node = (bundle_node*)chunk;
    char* cpy = (char*)chunk + sizeof(bundle_node);

    memcpy(cpy, data - 4, length + 4);

    new (node) bundle_node(timeout, cpy, endpoint);

    bundle_q.insert(*node);
}

void sc_scheduled_bundles::execute_bundles(time_tag const& last, time_tag const& now) {
    World* world = &sc_factory->world;

    while (!bundle_q.empty()) {
        bundle_node& front = *bundle_q.top();
        time_tag const& next_timestamp = front.timeout_;

        if (now < next_timestamp)
            break;

        if (last < next_timestamp) {
            // between last and now
            time_tag time_since_last = next_timestamp - last;
            float samples_since_last = time_since_last.to_samples(world->mSampleRate);

            float sample_offset;
            float subsample_offset = std::modf(samples_since_last, &sample_offset);

            world->mSampleOffset = (int)sample_offset;
            world->mSubsampleOffset = subsample_offset;
        } else
            world->mSampleOffset = world->mSubsampleOffset = 0;

        front.run();
        bundle_q.erase_and_dispose(bundle_q.top(), &dispose_bundle);
    }

    world->mSampleOffset = world->mSubsampleOffset = 0;
}

sc_osc_handler::sc_osc_handler(ServerProgramOptions const& args):
    sc_notify_observers(detail::network_thread::io_context_, args.mMaxLogins),
    tcp_acceptor_(detail::network_thread::io_context_),
    tcp_password_(args.mPassword ? args.mPassword : "") {
    if (args.mRealTime) {
        if (args.mTcpPort.has_value() && !open_socket(IPPROTO_TCP, args.mBindAddress, *args.mTcpPort))
            throw std::runtime_error("cannot open TCP socket");
        if (args.mUdpPort.has_value() && !open_socket(IPPROTO_UDP, args.mBindAddress, *args.mUdpPort))
            throw std::runtime_error("cannot open UDP socket");
    }
}

void sc_osc_handler::open_tcp_acceptor(ip::address address, unsigned int port) {
    if (address.is_v6())
        tcp_acceptor_.open(tcp::v6());
    else
        tcp_acceptor_.open(tcp::v4());

    tcp_acceptor_.bind(tcp::endpoint(address, port));
    tcp_acceptor_.listen();
    start_tcp_accept();
}

void sc_osc_handler::open_udp_socket(ip::address address, unsigned int port) {
    if (address.is_v6())
        sc_notify_observers::udp_socket.open(udp::v6());
    else
        sc_notify_observers::udp_socket.open(udp::v4());

    try {
        boost::asio::socket_base::send_buffer_size send_buffer_size;
        udp_socket.get_option(send_buffer_size);
        int default_buffer_size = send_buffer_size.value();
        if (default_buffer_size < sc_osc_handler::udp_send_buffer_size) {
            send_buffer_size = sc_osc_handler::udp_send_buffer_size;
            boost::system::error_code ec;
            udp_socket.set_option(send_buffer_size, ec);
            if (ec && default_buffer_size < sc_osc_handler::udp_fallback_buffer_size) {
                send_buffer_size = sc_osc_handler::udp_fallback_buffer_size;
                udp_socket.set_option(send_buffer_size);
            }
        }
    } catch (boost::system::system_error& e) {
        std::cout << "WARNING: failed to set send buffer size"
                  << " (" << e.what() << ")\n";
    }

    try {
        boost::asio::socket_base::receive_buffer_size receieve_buffer_size;
        udp_socket.get_option(receieve_buffer_size);
        int default_buffer_size = receieve_buffer_size.value();
        if (default_buffer_size < sc_osc_handler::udp_receive_buffer_size) {
            receieve_buffer_size = sc_osc_handler::udp_receive_buffer_size;
            boost::system::error_code ec;
            udp_socket.set_option(receieve_buffer_size, ec);
            if (ec && default_buffer_size < sc_osc_handler::udp_fallback_buffer_size) {
                receieve_buffer_size = sc_osc_handler::udp_fallback_buffer_size;
                udp_socket.set_option(receieve_buffer_size);
            }
        }
    } catch (boost::system::system_error& e) {
        std::cout << "WARNING: failed to set receieve buffer size"
                  << " (" << e.what() << ")\n";
    }

    sc_notify_observers::udp_socket.bind(udp::endpoint(address, port));
}

bool sc_osc_handler::open_socket(int protocol, ip::address address, unsigned int port) {
    try {
        if (protocol == IPPROTO_TCP) {
            open_tcp_acceptor(address, port);
            return true;
        } else if (protocol == IPPROTO_UDP) {
            open_udp_socket(address, port);
            start_receive_udp();
            return true;
        }
    } catch (const boost::system::system_error& exc) {
        // Special verbose message to help with common issue. Issue #3969
        if (exc.code() == boost::system::errc::address_in_use) {
            std::cout << "\n*** ERROR: failed to open " << (protocol == IPPROTO_TCP ? "TCP" : "UDP")
                      << " socket: address in use.\n"
                         "This could be because another instance of supernova is already using it.\n"
                         "You can use SuperCollider (sclang) to kill all running servers by running `Server.killAll`.\n"
                         "You can also kill supernova using a terminal or your operating system's task manager."
                      << std::endl;
            std::exit(1);
        }

        // Allow other exceptions to propagate upward so they can be caught and printed in main.
        throw;
    }

    return false;
}

void sc_osc_handler::start_receive_udp() {
    sc_notify_observers::udp_socket.async_receive_from(buffer(recv_buffer_), udp_remote_endpoint_,
                                                       std::bind(&sc_osc_handler::handle_receive_udp, this, _1, _2));
}

void sc_osc_handler::handle_receive_udp(const boost::system::error_code& error, std::size_t bytes_transferred) {
    if (unlikely(error == error::operation_aborted))
        return; /* we're done */

    if (error) {
        std::cout << "(supernova) sc_osc_handler received error code " << error << std::endl;
        start_receive_udp();
        return;
    }

    handle_packet_async(recv_buffer_.data(), bytes_transferred, std::make_shared<udp_endpoint>(udp_remote_endpoint_));

    start_receive_udp();
    return;
}

void sc_osc_handler::tcp_connection::start(sc_osc_handler* self) {
    namespace asio = boost::asio;
    typedef boost::endian::big_int32_t big_int32_t;
    ip::tcp::no_delay option(true);
    socket_.set_option(option);

    const bool check_password = !self->tcp_password_.empty();

    if (check_password) {
        std::array<char, 32> password;
        big_int32_t msglen;
        for (unsigned int i = 0; i != 4; ++i) {
            size_t size = socket_.receive(asio::buffer(&msglen, 4));
            if (size != sizeof(big_int32_t))
                return;

            if (msglen > password.size())
                return;

            size = socket_.receive(asio::buffer(password.data(), msglen));

            bool verified = true;
            if (size != msglen || self->tcp_password_ != password.data())
                verified = false;

            if (!verified)
                throw std::runtime_error("cannot verify password");
        }
    }

    osc_handler = self;

    async_read_msg_size();
}

void sc_osc_handler::tcp_connection::send(const char* data, size_t length) {
    std::lock_guard<std::mutex> lock(socket_mutex_);
    try {
        boost::endian::big_int32_t len(length);

        socket_.send(boost::asio::buffer(&len, sizeof(len)));
        size_t written = socket_.send(boost::asio::buffer(data, length));
        assert(length == written);
    } catch (std::exception const& err) { std::cout << "Exception when sending message over TCP: " << err.what(); }
}

bool sc_osc_handler::tcp_connection::match(const nova_endpoint& other) const {
    if (auto ep = dynamic_cast<const sc_osc_handler::tcp_connection*>(&other)) {
        return *this == *ep;
    }
    return false;
}

void sc_osc_handler::tcp_connection::async_read_msg_size() {
    namespace asio = boost::asio;
    pointer ptr = std::static_pointer_cast<sc_osc_handler::tcp_connection>(shared_from_this());

    asio::async_read(socket_, asio::buffer(&msg_size_, 4),
                     [=](const boost::system::error_code& error, std::size_t bytes_transferred) {
                         if (error == boost::asio::error::eof)
                             return; // connection closed

                         if (error) {
                             std::cout << "tcp_connection received error: " << error.message() << std::endl;
                             return;
                         }

                         ptr->handle_message_size();
                     });
}

void sc_osc_handler::tcp_connection::handle_message_size() {
    msg_buffer_.resize(msg_size_);

    namespace asio = boost::asio;
    pointer ptr = std::static_pointer_cast<sc_osc_handler::tcp_connection>(shared_from_this());
    asio::async_read(socket_, asio::buffer(msg_buffer_),
                     [=](const boost::system::error_code& error, std::size_t bytes_transferred) {
                         if (error == boost::asio::error::eof)
                             return; // connection closed

                         if (error) {
                             std::cout << "tcp_connection received error: " << error.message() << std::endl;
                             return;
                         }
                         assert(bytes_transferred == ptr->msg_size_);

                         ptr->handle_message();
                     });
}

void sc_osc_handler::tcp_connection::handle_message() {
    assert(msg_size_ == msg_buffer_.size());

    osc_handler->handle_packet_async(msg_buffer_.data(), msg_buffer_.size(), shared_from_this());
    async_read_msg_size();
}

void sc_osc_handler::start_tcp_accept() {
    auto new_connection = tcp_connection::create(tcp_acceptor_.get_executor());

    tcp_acceptor_.async_accept(new_connection->socket(),
                               std::bind(&sc_osc_handler::handle_tcp_accept, this, new_connection, _1));
}

void sc_osc_handler::handle_tcp_accept(tcp_connection::pointer new_connection, const boost::system::error_code& error) {
    if (!error)
        new_connection->start(this);

    start_tcp_accept();
}

void sc_osc_handler::handle_packet_async(const char* data, size_t length, endpoint_ptr const& endpoint) {
    received_packet* p = received_packet::alloc_packet(data, length, endpoint);
    if (!p)
        return;

    if (dump_osc_packets == 1) {
        ReceivedPacket packet(data, length);

        if (packet.IsMessage()) {
            ReceivedMessage message(packet);

            const char* address = message.AddressPattern();
            if (strcmp(address, "/status") != 0) // we ignore /status messages
                std::cout << "received osc message " << message << std::endl;
        } else
            std::cout << "received osc bundle " << packet << std::endl;
    }

    instance->add_sync_callback(p);
}

time_tag sc_osc_handler::handle_bundle_nrt(const char* data, size_t length) {
    ReceivedPacket packet(data, length);
    if (!packet.IsBundle())
        throw std::runtime_error("packet needs to be an osc bundle");

    ReceivedBundle bundle(packet);
    handle_bundle<false>(bundle, nullptr);
    return bundle.TimeTag();
}

sc_osc_handler::received_packet* sc_osc_handler::received_packet::alloc_packet(const char* data, size_t length,
                                                                               endpoint_ptr const& remote_endpoint) {
    /* received_packet struct and data array are located in one memory chunk */
    void* chunk = received_packet::allocate(sizeof(received_packet) + length);
    if (!chunk) {
        std::cerr << "Memory allocation failure: OSC message not handled\n";
        return nullptr;
    }

    received_packet* p = (received_packet*)chunk;
    char* cpy = (char*)(chunk) + sizeof(received_packet);
    memcpy(cpy, data, length);

    new (p) received_packet(cpy, length, remote_endpoint);
    return p;
}

void sc_osc_handler::received_packet::run() { instance->handle_packet(data, length, endpoint_); }

void sc_osc_handler::handle_packet(const char* data, std::size_t length, endpoint_ptr const& endpoint) {
    ReceivedPacket packet(data, length);
    if (packet.IsBundle()) {
        ReceivedBundle bundle(packet);
        handle_bundle<true>(bundle, endpoint);
    } else {
        ReceivedMessage message(packet);
        handle_message<true>(message, packet.Size(), endpoint);
    }
}

template <bool realtime>
void sc_osc_handler::handle_bundle(ReceivedBundle const& bundle, endpoint_ptr const& endpoint) {
    time_tag bundle_time = bundle.TimeTag();

    typedef osc::ReceivedBundleElementIterator bundle_iterator;
    typedef osc::ReceivedBundleElement bundle_element;

    if (bundle_time < now) {
        if (!bundle_time.is_immediate()) {
            time_tag late = now - bundle_time;
            log_printf("late: %f\n", late.to_seconds());
        };
        for (bundle_iterator it = bundle.ElementsBegin(); it != bundle.ElementsEnd(); ++it) {
            bundle_element const& element = *it;

            if (element.IsBundle()) {
                ReceivedBundle inner_bundle(element);
                handle_bundle<realtime>(inner_bundle, endpoint);
            } else {
                ReceivedMessage message(element);
                handle_message<realtime>(message, element.Size(), endpoint);
            }
        }
    } else {
        for (bundle_iterator it = bundle.ElementsBegin(); it != bundle.ElementsEnd(); ++it) {
            bundle_element const& element = *it;
            scheduled_bundles.insert_bundle(bundle_time, element.Contents(), element.Size(), endpoint);
        }
    }
}

template <bool realtime>
void sc_osc_handler::handle_message(ReceivedMessage const& message, size_t msg_size, endpoint_ptr const& endpoint) {
    try {
        if (message.AddressPatternIsUInt32())
            handle_message_int_address<realtime>(message, msg_size, endpoint);
        else
            handle_message_sym_address<realtime>(message, msg_size, endpoint);
    } catch (std::exception const& e) { log_printf("exception in handle_message: %s\n", e.what()); }
}

namespace {

typedef osc::ReceivedMessage ReceivedMessage;

int addr_pattern_size(ReceivedMessage const& msg) { return msg.TypeTags() - 1 - msg.AddressPattern(); }

int first_arg_as_int(ReceivedMessage const& message) {
    osc::ReceivedMessageArgumentStream args = message.ArgumentStream();
    osc::int32 val;

    args >> val;

    return val;
}

template <bool realtime> void handle_quit(endpoint_ptr const& endpoint) {
    if (instance->quit_received) {
        log_printf("/quit: already received\n");
        cmd_dispatcher<realtime>::fire_io_callback([=]() { send_fail_message(endpoint, "/quit", "already received"); });
        return;
    }

    instance->quit_received = true;

    cmd_dispatcher<realtime>::fire_io_callback([=]() {
        instance->prepare_to_terminate();
        send_done_message(endpoint, "/quit");
        instance->terminate();
    });
}

template <bool realtime> void handle_notify(ReceivedMessage const& message, endpoint_ptr const& endpoint) {
    osc::int32 enable = 0;
    osc::int32 id = -1;
    osc::ReceivedMessageArgumentStream args = message.ArgumentStream();
    args >> enable;
    if (!args.Eos())
        args >> id;

    // IMPORTANT: observers must only be accessed on the IO thread!
    cmd_dispatcher<realtime>::fire_io_callback([=]() {
        if (enable) {
            const auto [error, client_id] = instance->add_observer(endpoint, id);
            if (error == sc_notify_observers::no_error) {
                send_done_message(endpoint, "/notify", (osc::int32)client_id,
                                  (osc::int32)instance->max_num_observers());
            } else {
                auto msg = sc_notify_observers::error_string(error);
                if (error == sc_notify_observers::already_registered)
                    // matches the behavior of scsynth
                    send_fail_message(endpoint, "/notify", msg, id);
                else
                    send_fail_message(endpoint, "/notify", msg);
                log_printf("/notify: %s\n", msg);
            }
        } else {
            const auto error = instance->remove_observer(endpoint);
            if (error == sc_notify_observers::no_error) {
                send_done_message(endpoint, "/notify");
            } else {
                auto msg = sc_notify_observers::error_string(error);
                send_fail_message(endpoint, "/notify", msg);
                log_printf("/notify: %s\n", msg);
            }
        }
    });
}

template <> void handle_notify<false>(ReceivedMessage const& message, endpoint_ptr const& endpoint) {}

template <bool realtime> void handle_status(endpoint_ptr const& endpoint) {
    if (unlikely(instance->quit_received)) // we don't reply once we are about to quit
        return;

    std::array<char, 1024> buffer;
    using i32 = osc::int32;

    float peak_load, average_load;
    instance->cpu_load(peak_load, average_load);

    osc::OutboundPacketStream p(buffer.data(), buffer.size());
    p << osc::BeginMessage("/status.reply") << (i32)1 /* unused */
      << (i32)sc_factory->ugen_count() /* ugens */
      << (i32)instance->synth_count() /* synths */
      << (i32)instance->group_count() /* groups */
      << (i32)instance->definition_count() /* synthdefs */
      << average_load /* average cpu % */
      << peak_load /* peak cpu % */
      << instance->get_samplerate() /* nominal samplerate */
      << instance->smooth_samplerate /* actual samplerate */
      << osc::EndMessage;

    movable_array message(p.Data(), p.Size());
    cmd_dispatcher<realtime>::fire_message(endpoint, std::move(message));
}

template <> void handle_status<false>(endpoint_ptr const& endpoint) {}

void handle_dumpOSC(ReceivedMessage const& message) {
    int val = first_arg_as_int(message);
    val = min(1, val); /* we just support one way of dumping osc messages */

    instance->dumpOSC(val); /* thread-safe */
}

template <bool realtime> void handle_sync(ReceivedMessage const& message, endpoint_ptr const& endpoint) {
    int id = first_arg_as_int(message);

    // ping pong: we go through the nrt->rt channel to ensure that earlier messages have been completely dispatched
    cmd_dispatcher<realtime>::fire_system_callback([=]() {
        cmd_dispatcher<realtime>::fire_rt_callback([=]() {
            cmd_dispatcher<realtime>::fire_io_callback([=]() {
                std::array<char, 128> buffer;
                osc::OutboundPacketStream p(buffer.data(), buffer.size());
                p << osc::BeginMessage("/synced") << id << osc::EndMessage;

                endpoint->send(p.Data(), p.Size());
            });
        });
    });
}

template <> void handle_sync<false>(ReceivedMessage const& message, endpoint_ptr const& endpoint) {}

void handle_clearSched() { instance->clear_scheduled_bundles(); }

void handle_error(ReceivedMessage const& message) {
    int val = first_arg_as_int(message);

    instance->set_error_posting(val); /* thread-safe */
}

template <bool realtime> void handle_version(endpoint_ptr const& endpoint) {
    if (unlikely(instance->quit_received))
        return;

    cmd_dispatcher<realtime>::fire_io_callback([=]() {
        std::array<char, 1024> buffer;
        using i32 = osc::int32;

        osc::OutboundPacketStream p(buffer.data(), buffer.size());
        p << osc::BeginMessage("/version.reply") << "supernova" << (i32)SC_VersionMajor << (i32)SC_VersionMinor
          << SC_VersionPostfix << SC_BranchOrTag << SC_CommitHash << osc::EndMessage;

        endpoint->send(p.Data(), p.Size());
    });
}

template <> void handle_version<false>(endpoint_ptr const& endpoint) {}

template <bool realtime> void handle_rtMemoryStatus(endpoint_ptr const& endpoint) {
    if (unlikely(instance->quit_received))
        return;

    std::array<char, 128> buffer;
    using i32 = osc::int32;

    const i32 free_memory = rt_pool.get_pool_size() - rt_pool.get_used_size();
    // Our version of TLSF does not provide an API function to query the largest free block.
    // TODO: fix this once we switch to a more recent implementation, e.g. Matt Conte's TLSF v3.1.
    const i32 largest_free_block = 0;

    osc::OutboundPacketStream p(buffer.data(), buffer.size());
    p << osc::BeginMessage("/rtMemoryStatus.reply") << free_memory << largest_free_block << osc::EndMessage;

    movable_array message(p.Data(), p.Size());

    cmd_dispatcher<realtime>::fire_message(endpoint, std::move(message));
}

template <> void handle_rtMemoryStatus<false>(endpoint_ptr const& endpoint) {}

void handle_unhandled_message(ReceivedMessage const& msg) {
    log_printf("unhandled message: %s\n", msg.AddressPattern());
}

static bool node_position_sanity_check(node_position_constraint const& constraint) {
    switch (constraint.second) {
    case head:
    case tail:
    case insert: {
        server_node* target = constraint.first;
        if (!target->is_group()) {
            log_printf("Invalid position constraint (target: %d, addAction: %d)\n", target->id(), constraint.second);
            return false;
        }
        break;
    }
    case before:
    case after:
    case replace:
        break;
    }

    return true;
}

sc_synth* add_synth(const char* name, int node_id, int action, int target_id) {
    if (!check_node_id(node_id))
        return nullptr;

    server_node* target = find_node(target_id);
    if (target == nullptr)
        return nullptr;

    node_position_constraint pos(target, node_position(action));
    if (!node_position_sanity_check(pos))
        return nullptr;

    abstract_synth* synth = instance->add_synth(name, node_id, pos);
    if (!synth)
        log_printf("Cannot create synth (synthdef: %s, node id: %d)\n", name, node_id);

    last_generated = node_id;
    return static_cast<sc_synth*>(synth);
}

/* extract float or int32 as float from argument iterator */
inline float extract_float_argument(osc::ReceivedMessageArgumentIterator const& it) {
    if (it->IsFloat())
        return it->AsFloatUnchecked();
    if (it->IsInt32())
        return float(it->AsInt32Unchecked());
    if (it->IsInt64())
        return float(it->AsInt64Unchecked());

    throw std::runtime_error("type cannot be converted to float");
}

inline void verify_argument(osc::ReceivedMessageArgumentIterator const& it,
                            osc::ReceivedMessageArgumentIterator const& end) {
    if (it == end)
        throw std::runtime_error("unexpected end of argument list");
}

template <bool IsAudio, typename slot_type>
void apply_control_bus_mapping(server_node& node, slot_type slot, size_t index, int bus) {
    if (node.is_synth())
        static_cast<sc_synth&>(node).map_control_bus<IsAudio>(slot, index, bus);
    else {
        static_cast<abstract_group&>(node).apply_on_children(
            [&](server_node& node) { apply_control_bus_mapping<IsAudio, slot_type>(node, slot, index, bus); });
    }
}

template <typename control_id_type>
void set_control_array(server_node* node, control_id_type control, osc::ReceivedMessageArgumentIterator& it) {
    size_t array_size = it->ComputeArrayItemCount();
    ++it;

    if (it->IsArrayBegin()) {
        // nested arrays are basically user errors, but we handle them like normal arrays
        log("Warning in /s_new handler: nested array argument detected");
        set_control_array<control_id_type>(node, control, it);
        return;
    } else {
        for (size_t i = 0; i != array_size; ++i) {
            if (it->IsString() || it->IsSymbol()) {
                char const* name = it->AsStringUnchecked();
                ++it;
                int bus_id;

                switch (name[0]) {
                case 'c':
                    bus_id = atoi(name + 1);
                    apply_control_bus_mapping<false>(*node, control, i, bus_id);
                    break;

                case 'a':
                    bus_id = atoi(name + 1);
                    apply_control_bus_mapping<true>(*node, control, i, bus_id);
                    break;

                default:
                    throw std::runtime_error("invalid name for control mapping");
                }
            } else {
                float value = extract_float_argument(it++);
                node->set_control_array_element(control, i, value);
            }
        }
    }

    if (!it->IsArrayEnd())
        throw std::runtime_error("missing array end tag");
    ++it; // skip array end
}

template <bool IsAudio, typename slot_type> void apply_control_bus_mapping(server_node& node, slot_type slot, int bus);

template <typename ControlSpecifier>
void set_control(server_node* node, ControlSpecifier const& control, osc::ReceivedMessageArgumentIterator& it) {
    if (it->IsArrayBegin())
        set_control_array(node, control, it);
    else if (it->IsString() || it->IsSymbol()) {
        char const* name = it->AsStringUnchecked();
        ++it;
        int bus_id;

        switch (name[0]) {
        case 'c':
            bus_id = atoi(name + 1);
            apply_control_bus_mapping<false>(*node, control, bus_id);
            break;

        case 'a':
            bus_id = atoi(name + 1);
            apply_control_bus_mapping<true>(*node, control, bus_id);
            break;

        default:
            throw std::runtime_error("invalid name for control mapping");
        }

    } else {
        float value = extract_float_argument(it++);
        node->set(control, value);
    }
}

/* set control values of node from string/float or int/float pair */
void set_control(server_node* node, osc::ReceivedMessageArgumentIterator& it,
                 osc::ReceivedMessageArgumentIterator end) {
    if (it->IsInt32()) {
        osc::int32 index = it->AsInt32Unchecked();
        ++it;
        if (it == end)
            return; // sclang sometimes uses an integer instead of an empty argument list
        set_control(node, index, it);
    } else if (it->IsString()) {
        const char* str = it->AsStringUnchecked();
        ++it;
        set_control(node, str, it);
    } else
        throw std::runtime_error("invalid argument");
}

void handle_s_new(ReceivedMessage const& msg) {
    osc::ReceivedMessageArgumentIterator args = msg.ArgumentsBegin(), end = msg.ArgumentsEnd();

    const char* def_name = args->AsString();
    ++args;
    int32_t id = args->AsInt32();
    ++args;

    if (id == -1)
        id = instance->generate_node_id();

    int32_t action, target;

    if (args != end) {
        action = args->AsInt32();
        ++args;
    } else
        action = 0;

    if (args != end) {
        target = args->AsInt32();
        ++args;
    } else
        target = 0;

    sc_synth* synth = add_synth(def_name, id, action, target);

    if (synth == nullptr)
        return;

    try {
        while (args != end)
            set_control(synth, args, end);
    } catch (std::exception& e) { log_printf("exception in /s_new: %s\n", e.what()); }
}


void handle_g_new(ReceivedMessage const& msg) {
    osc::ReceivedMessageArgumentStream args = msg.ArgumentStream();

    while (!args.Eos()) {
        osc::int32 node_id, action, target_id;
        args >> node_id >> action >> target_id;

        if (node_id == -1)
            node_id = instance->generate_node_id();
        else if (!check_node_id(node_id))
            continue;

        server_node* target = find_node(target_id);

        if (!target)
            continue;

        node_position_constraint pos(target, node_position(action));
        if (!node_position_sanity_check(pos))
            continue;

        instance->add_group(node_id, pos);
        last_generated = node_id;
    }
}

void handle_g_freeall(ReceivedMessage const& msg) {
    osc::ReceivedMessageArgumentStream args = msg.ArgumentStream();

    while (!args.Eos()) {
        osc::int32 id;
        args >> id;

        abstract_group* group = find_group(id);
        if (!group)
            continue;

        instance->group_free_all(group);
    }
}

void handle_g_deepFree(ReceivedMessage const& msg) {
    osc::ReceivedMessageArgumentStream args = msg.ArgumentStream();

    while (!args.Eos()) {
        osc::int32 id;
        args >> id;

        abstract_group* group = find_group(id);
        if (!group)
            continue;

        instance->group_free_deep(group);
    }
}

void g_query_tree_fill_node(osc::OutboundPacketStream& p, bool flag, server_node const& node) {
    p << osc::int32(node.id());
    if (node.is_synth())
        p << -1;
    else
        p << osc::int32(static_cast<abstract_group const&>(node).child_count());

    if (node.is_synth()) {
        sc_synth const& scsynth = static_cast<sc_synth const&>(node);
        p << scsynth.definition_name();

        if (flag) {
            osc::int32 controls = scsynth.mNumControls;
            p << controls;

            for (int i = 0; i != controls; ++i) {
                const char* name_of_slot = scsynth.name_of_slot(i);
                if (name_of_slot)
                    p << name_of_slot;
                else
                    p << osc::int32(i);

                char str[10];
                if (scsynth.getMappedSymbol(i, str))
                    p << str;
                else
                    p << scsynth.mControls[i];
            }
        }
    } else {
        abstract_group const& group = static_cast<abstract_group const&>(node);

        group.apply_on_children([&](server_node const& node) { g_query_tree_fill_node(p, flag, node); });
    }
}

template <bool realtime> void g_query_tree(int node_id, bool include_synth_controls, endpoint_ptr const& endpoint) {
    server_node* node = find_node(node_id);
    if (!node || node->is_synth())
        return;

    abstract_group* group = static_cast<abstract_group*>(node);

    // The buffer is large enough to hold the max. UDP packet size, see big_scpacket.
    // Eventually, we need to come up with a better replacement for /g_queryTree
    // that is not restricted by the UDP packet size limit.
    std::array<char, max_udp_payload_size> buffer;

    try {
        osc::OutboundPacketStream p(buffer.data(), buffer.size());
        p << osc::BeginMessage("/g_queryTree.reply") << (include_synth_controls ? 1 : 0) << node_id
          << osc::int32(group->child_count());

        group->apply_on_children(
            [&](server_node const& node) { g_query_tree_fill_node(p, include_synth_controls, node); });

        p << osc::EndMessage;

        movable_array<char> message(p.Data(), p.Size());
        cmd_dispatcher<realtime>::fire_message(endpoint, std::move(message));
    } catch (osc::Exception const& e) {
        log_printf("ERROR: could not send /g_queryTree reply: message exceeds size limit of %d bytes.\n",
                   (int)buffer.size());
    }
}

template <bool realtime> void handle_g_queryTree(ReceivedMessage const& msg, endpoint_ptr const& endpoint) {
    osc::ReceivedMessageArgumentStream args = msg.ArgumentStream();

    while (!args.Eos()) {
        try {
            osc::int32 id, flag;
            args >> id >> flag;
            g_query_tree<realtime>(id, flag, endpoint);
        } catch (std::exception& e) { log_printf("exception in handle_g_queryTree: %s\n", e.what()); }
    }
}

typedef std::basic_stringstream <char,
                                 std::char_traits <char>/*,
                                 rt_pool_allocator<char>*/ > rt_string_stream;

void fill_spaces(rt_string_stream& stream, int level) {
    for (int i = 0; i != level * 3; ++i)
        stream << ' ';
}

void dump_controls(rt_string_stream& stream, abstract_synth const& synth, int indentation_level) {
    const size_t number_of_slots = synth.number_of_slots();

    bool eol_pending = false;

    for (size_t control_index = 0; control_index != number_of_slots; ++control_index) {
        const char* name_of_slot = synth.name_of_slot(control_index);

        if (name_of_slot) {
            if (eol_pending) {
                stream << std::endl;
                eol_pending = false;
            }

            fill_spaces(stream, indentation_level);
            stream << synth.name_of_slot(control_index) << ": ";
            eol_pending = true;
        } else
            stream << ", ";

        char str[10];
        if (synth.getMappedSymbol(control_index, str))
            stream << str;
        else
            stream << synth.get(control_index);
    }
    if (eol_pending)
        stream << std::endl;
}

void g_dump_node(rt_string_stream& stream, server_node& node, bool flag, int level) {
    fill_spaces(stream, level);

    if (node.is_synth()) {
        abstract_synth const& synth = static_cast<abstract_synth const&>(node);
        stream << synth.id() << " " << synth.definition_name() << std::endl;

        if (flag)
            dump_controls(stream, synth, level + 1);

    } else {
        abstract_group& group = static_cast<abstract_group&>(node);
        stream << group.id();

        if (group.is_parallel())
            stream << " parallel group";
        else
            stream << " group";
        stream << std::endl;

        group.apply_on_children([&](server_node& node) { g_dump_node(stream, node, flag, level + 1); });
    }
}

void g_dump_tree(int id, bool flag) {
    server_node* node = find_node(id);
    if (!node)
        return;

    // FIXME: can we completely avoid all internal allocations?
    rt_string_stream stream;
    stream << "NODE TREE Group " << id << std::endl;

    g_dump_node(stream, *node, flag, 1);
    stream << "END NODE TREE Group " << id << std::endl;
    auto msg = stream.str();
    log(msg.c_str(), msg.size());
}

void handle_g_dumpTree(ReceivedMessage const& msg) {
    osc::ReceivedMessageArgumentStream args = msg.ArgumentStream();

    while (!args.Eos()) {
        try {
            osc::int32 id, flag;
            args >> id >> flag;
            g_dump_tree(id, flag);
        } catch (std::exception& e) { log_printf("exception in /g_dumpTree: %s\n", e.what()); }
    }
}

void handle_n_free(ReceivedMessage const& msg) {
    osc::ReceivedMessageArgumentStream args = msg.ArgumentStream();

    while (!args.Eos()) {
        try {
            osc::int32 id;
            args >> id;

            server_node* node = find_node(id);
            if (!node)
                continue;

            instance->free_node(node);
        } catch (std::exception& e) { log_printf("exception in /n_free: %s\n", e.what()); }
    }
}

/** macro to define an os command handler with a starting node id
 *
 *  it is mainly intended as decorator to avoid duplicate error handling code
 */
#define HANDLE_N_DECORATOR(cmd, function)                                                                              \
    void handle_n_##cmd(ReceivedMessage const& msg) {                                                                  \
        osc::ReceivedMessageArgumentIterator it = msg.ArgumentsBegin();                                                \
        osc::int32 id = it->AsInt32();                                                                                 \
        ++it;                                                                                                          \
                                                                                                                       \
        server_node* node = find_node(id);                                                                             \
        if (!node)                                                                                                     \
            return;                                                                                                    \
                                                                                                                       \
        try {                                                                                                          \
            while (it != msg.ArgumentsEnd())                                                                           \
                function(node, it);                                                                                    \
        } catch (std::exception & e) { log_printf("Exception during /n_" #cmd "handler: %s\n", e.what()); }            \
    }

void set_control(server_node* node, osc::ReceivedMessageArgumentIterator& it) {
    if (it->IsInt32()) {
        osc::int32 index = it->AsInt32Unchecked();
        ++it;
        set_control(node, index, it);
    } else if (it->IsString()) {
        const char* str = it->AsStringUnchecked();
        ++it;
        set_control(node, str, it);
    } else
        throw std::runtime_error("invalid argument");
}


HANDLE_N_DECORATOR(set, set_control)

void set_control_n(server_node* node, osc::ReceivedMessageArgumentIterator& it) {
    if (it->IsInt32()) {
        osc::int32 index = it->AsInt32Unchecked();
        ++it;
        osc::int32 count = it->AsInt32();
        ++it;

        for (int i = 0; i != count; ++i)
            node->set(index + i, extract_float_argument(it++));
    } else if (it->IsString()) {
        const char* str = it->AsStringUnchecked();
        ++it;
        osc::int32 count = it->AsInt32();
        ++it;

        sized_array<float> values(count);
        for (int i = 0; i != count; ++i)
            values[i] = extract_float_argument(it++);

        node->set_control_array(str, count, values.data());
    } else
        throw std::runtime_error("invalid argument");
}

HANDLE_N_DECORATOR(setn, set_control_n)

void fill_control(server_node* node, osc::ReceivedMessageArgumentIterator& it) {
    if (it->IsInt32()) {
        osc::int32 index = it->AsInt32Unchecked();
        ++it;
        osc::int32 count = it->AsInt32();
        ++it;
        float value = extract_float_argument(it++);

        for (int i = 0; i != count; ++i)
            node->set(index + i, value);
    } else if (it->IsString()) {
        const char* str = it->AsStringUnchecked();
        ++it;
        osc::int32 count = it->AsInt32();
        ++it;
        float value = extract_float_argument(it++);

        sized_array<float> values(count);
        for (int i = 0; i != count; ++i)
            values[i] = value;

        node->set_control_array(str, count, values.data());
    } else
        throw std::runtime_error("invalid argument");
}

HANDLE_N_DECORATOR(fill, fill_control)

template <bool IsAudio, typename slot_type>
void apply_control_bus_mapping(server_node& node, slot_type slot, int bus_index) {
    if (node.is_synth())
        static_cast<sc_synth&>(node).map_control_bus<IsAudio>(slot, bus_index);
    else {
        static_cast<abstract_group&>(node).apply_on_children(
            [&](server_node& node) { apply_control_bus_mapping<IsAudio, slot_type>(node, slot, bus_index); });
    }
}

template <bool IsAudio, typename slot_type>
void apply_control_busn_mapping(server_node& node, slot_type slot, int bus_index, int count) {
    if (node.is_synth())
        static_cast<sc_synth&>(node).map_control_buses<IsAudio>(slot, bus_index, count);
    else {
        static_cast<abstract_group&>(node).apply_on_children(
            [&](server_node& node) { apply_control_busn_mapping<IsAudio, slot_type>(node, slot, bus_index, count); });
    }
}

template <bool IsAudio> void map_control(server_node* node, osc::ReceivedMessageArgumentIterator& it) {
    if (it->IsInt32()) {
        osc::int32 control_index = it->AsInt32Unchecked();
        ++it;
        osc::int32 control_bus_index = it->AsInt32();
        ++it;

        apply_control_bus_mapping<IsAudio>(*node, control_index, control_bus_index);
    } else if (it->IsString()) {
        const char* control_name = it->AsStringUnchecked();
        ++it;
        osc::int32 control_bus_index = it->AsInt32();
        ++it;

        apply_control_bus_mapping<IsAudio>(*node, control_name, control_bus_index);
    } else
        throw std::runtime_error("invalid argument");
}

template <bool IsAudio> void mapn_control(server_node* node, osc::ReceivedMessageArgumentIterator& it) {
    if (it->IsInt32()) {
        osc::int32 control_index = it->AsInt32Unchecked();
        ++it;
        osc::int32 bus_index = it->AsInt32();
        ++it;
        osc::int32 count = it->AsInt32();
        ++it;

        apply_control_busn_mapping<IsAudio>(*node, control_index, bus_index, count);
    } else if (it->IsString()) {
        const char* control_name = it->AsStringUnchecked();
        ++it;
        osc::int32 bus_index = it->AsInt32();
        ++it;
        osc::int32 count = it->AsInt32();
        ++it;

        apply_control_busn_mapping<IsAudio>(*node, control_name, bus_index, count);
    } else
        throw std::runtime_error("invalid argument");
}


HANDLE_N_DECORATOR(map, map_control<false>)
HANDLE_N_DECORATOR(mapa, map_control<true>)
HANDLE_N_DECORATOR(mapn, mapn_control<false>)
HANDLE_N_DECORATOR(mapan, mapn_control<true>)

template <nova::node_position Relation> void handle_n_before_or_after(ReceivedMessage const& msg) {
    osc::ReceivedMessageArgumentStream args = msg.ArgumentStream();

    while (!args.Eos()) {
        osc::int32 node_a, node_b;
        args >> node_a >> node_b;

        server_node* node = find_node(node_a);
        if (!node)
            continue;

        server_node* target_node = find_node(node_b);
        if (!target_node)
            continue;

        abstract_group::move_before_or_after<Relation>(node, target_node);
        instance->notification_node_moved(node);
    }

    instance->request_dsp_queue_update();
}

template <nova::node_position Position> void handle_g_head_or_tail(ReceivedMessage const& msg) {
    osc::ReceivedMessageArgumentStream args = msg.ArgumentStream();

    while (!args.Eos()) {
        osc::int32 node_id, target_id;
        args >> target_id >> node_id;

        server_node* node = find_node(node_id);
        if (!node)
            continue;

        abstract_group* target_group = find_group(target_id);
        if (!target_group)
            continue;

        abstract_group::move_to_head_or_tail<Position>(node, target_group);
        instance->notification_node_moved(node);
    }
    instance->request_dsp_queue_update();
}

template <bool realtime> void handle_n_query(ReceivedMessage const& msg, endpoint_ptr const& endpoint) {
    osc::ReceivedMessageArgumentStream args = msg.ArgumentStream();

    while (!args.Eos()) {
        osc::int32 node_id;
        args >> node_id;

        server_node* node = find_node(node_id);
        if (!node)
            continue;

        std::array<char, 128> buffer; // 128 byte should be enough
        osc::OutboundPacketStream p(buffer.data(), buffer.size());
        p << osc::BeginMessage("/n_info");
        fill_notification(node, p);

        movable_array<char> message(p.Data(), p.Size());
        cmd_dispatcher<realtime>::fire_message(endpoint, std::move(message));
    }
}

void handle_n_order(ReceivedMessage const& msg) {
    osc::ReceivedMessageArgumentStream args = msg.ArgumentStream();

    osc::int32 action, target_id;
    args >> action >> target_id;

    server_node* target = find_node(target_id);

    if (target == nullptr)
        return;

    abstract_group* target_parent;
    if (action == before || action == after)
        target_parent = target->get_parent();
    else {
        if (target->is_synth())
            throw std::runtime_error("invalid argument for n_order: argument is no synth");
        target_parent = static_cast<abstract_group*>(target);
    }

    while (!args.Eos()) {
        osc::int32 node_id;
        args >> node_id;

        server_node* node = find_node(node_id);
        if (node == nullptr)
            continue;

        abstract_group* node_parent = node->get_parent();

        /** TODO: this can be optimized if node_parent == target_parent */
        node_parent->remove_child(node);
        if (action == before || action == after)
            target_parent->add_child(node, std::make_pair(target, node_position(action)));
        else
            target_parent->add_child(node, node_position(action));

        instance->notification_node_moved(node);
    }
    instance->request_dsp_queue_update();
}


void handle_n_run(ReceivedMessage const& msg) {
    osc::ReceivedMessageArgumentStream args = msg.ArgumentStream();

    while (!args.Eos()) {
        osc::int32 node_id, run_flag;
        args >> node_id >> run_flag;

        server_node* node = find_node(node_id);
        if (!node)
            continue;

        if (run_flag)
            instance->node_resume(node);
        else
            instance->node_pause(node);
    }
}

void enable_tracing(server_node& node) {
    if (node.is_synth()) {
        sc_synth& synth = static_cast<sc_synth&>(node);
        synth.enable_tracing();
    } else {
        abstract_group& group = static_cast<abstract_group&>(node);
        group.apply_on_children(enable_tracing);
    }
}

void handle_n_trace(ReceivedMessage const& msg) {
    osc::ReceivedMessageArgumentStream args = msg.ArgumentStream();

    while (!args.Eos()) {
        osc::int32 node_id;
        args >> node_id;

        server_node* node = find_node(node_id);
        if (!node)
            continue;

        enable_tracing(*node);
    }
}


void handle_s_noid(ReceivedMessage const& msg) {
    osc::ReceivedMessageArgumentStream args = msg.ArgumentStream();

    while (!args.Eos()) {
        osc::int32 node_id;
        args >> node_id;
        instance->synth_reassign_id(node_id);
    }
}

int32_t get_control_index(sc_synth* s, osc::ReceivedMessageArgumentIterator& it, osc::OutboundPacketStream& p) {
    int32_t control;
    if (it->IsInt32()) {
        control = it->AsInt32Unchecked();
        ++it;
        p << control;
    } else if (it->IsString()) {
        const char* control_str = it->AsStringUnchecked();
        ++it;
        control = s->resolve_slot(control_str);
        p << control_str;
    } else if (it->IsSymbol()) {
        const char* control_str = it->AsSymbolUnchecked();
        ++it;
        control = s->resolve_slot(control_str);
        p << osc::Symbol(control_str);
    } else
        throw std::runtime_error("wrong argument type");
    return control;
}

template <bool realtime> void handle_s_get(ReceivedMessage const& msg, size_t msg_size, endpoint_ptr const& endpoint) {
    osc::ReceivedMessageArgumentIterator it = msg.ArgumentsBegin();

    if (!it->IsInt32())
        throw std::runtime_error("wrong argument type");

    int32_t node_id = it->AsInt32Unchecked();
    ++it;

    server_node* node = find_node(node_id);
    if (!node || !node->is_synth())
        throw std::runtime_error("node is not a synth");

    sc_synth* s = static_cast<sc_synth*>(node);

    size_t alloc_size = msg_size + sizeof(float) * (msg.ArgumentCount() - 1) + 128;

    sized_array<char, rt_pool_allocator<char>> buffer(alloc_size);

    osc::OutboundPacketStream p(buffer.data(), buffer.size());
    p << osc::BeginMessage("/n_set") << node_id;

    while (it != msg.ArgumentsEnd()) {
        int32_t control = get_control_index(s, it, p);
        p << s->get(control);
    }
    p << osc::EndMessage;

    movable_array<char> message(p.Data(), p.Size());
    cmd_dispatcher<realtime>::fire_message(endpoint, std::move(message));
}

template <bool realtime> void handle_s_getn(ReceivedMessage const& msg, size_t msg_size, endpoint_ptr const& endpoint) {
    osc::ReceivedMessageArgumentIterator it = msg.ArgumentsBegin();

    if (!it->IsInt32())
        throw std::runtime_error("wrong argument type");

    int32_t node_id = it->AsInt32Unchecked();
    ++it;

    server_node* node = find_node(node_id);
    if (!node || !node->is_synth())
        throw std::runtime_error("node is not a synth");

    sc_synth* s = static_cast<sc_synth*>(node);

    /* count argument values */
    size_t argument_count = 0;
    for (osc::ReceivedMessageArgumentIterator local = it; local != msg.ArgumentsEnd(); ++local) {
        ++local; /* skip control */
        if (local == msg.ArgumentsEnd())
            break;
        if (!local->IsInt32())
            throw std::runtime_error("invalid count");
        argument_count += local->AsInt32Unchecked();
    }

    size_t alloc_size = msg_size + sizeof(float) * (argument_count) + 128;

    sized_array<char, rt_pool_allocator<char>> buffer(alloc_size);

    osc::OutboundPacketStream p(buffer.data(), buffer.size());
    p << osc::BeginMessage("/n_setn") << node_id;

    while (it != msg.ArgumentsEnd()) {
        int32_t control = get_control_index(s, it, p);

        if (!it->IsInt32())
            throw std::runtime_error("integer argument expected");

        int32_t control_count = it->AsInt32Unchecked();
        ++it;
        if (control_count < 0)
            break;

        p << control_count;

        for (int i = 0; i != control_count; ++i)
            p << s->get(control + i);
    }
    p << osc::EndMessage;

    movable_array<char> message(p.Data(), p.Size());
    cmd_dispatcher<realtime>::fire_message(endpoint, std::move(message));
}


/** wrapper class for osc completion message
 */
struct completion_message {
    /** constructor should only be used from the real-time thread */
    completion_message(size_t size, const void* data): size_(size) {
        if (size) {
            data_ = system_callback::allocate(size);
            memcpy(data_, data, size);
        }
    }

    /** default constructor creates uninitialized object */
    completion_message(): size_(0) {}

    completion_message(completion_message const& rhs) = delete;
    completion_message operator=(completion_message const& rhs) = delete;

    completion_message(completion_message&& rhs) { operator=(std::forward<completion_message>(rhs)); }

    completion_message& operator=(completion_message&& rhs) {
        size_ = rhs.size_;
        data_ = rhs.data_;
        rhs.size_ = 0;
        return *this;
    }

    ~completion_message() {
        if (size_)
            system_callback::deallocate(data_);
    }

    /** handle package in the rt thread
     *  not to be called from the rt thread
     */
    void trigger_async(endpoint_ptr const& endpoint) {
        if (size_) {
            sc_osc_handler::received_packet* p =
                sc_osc_handler::received_packet::alloc_packet((char*)data_, size_, endpoint);
            if (p)
                instance->add_sync_callback(p);
        }
    }

    /** handle package directly
     *  only to be called from the rt thread
     */
    void handle(endpoint_ptr const& endpoint) const {
        if (size_)
            instance->handle_packet((char*)data_, size_, endpoint);
    }

    size_t size_;
    void* data_;
};

completion_message extract_completion_message(osc::ReceivedMessageArgumentStream& args) {
    osc::Blob blob(nullptr, 0);

    if (!args.Eos()) {
        try {
            args >> blob;
        } catch (osc::WrongArgumentTypeException& e) {}
    }

    return completion_message(blob.size, blob.data);
}

completion_message extract_completion_message(osc::ReceivedMessageArgumentIterator& it) {
    const void* data = nullptr;
    osc::osc_bundle_element_size_t length = 0;

    if (it->IsBlob())
        it->AsBlobUnchecked(data, length);
    ++it;
    return completion_message(length, data);
}

// must be called from rt thread
void handle_completion_message(completion_message&& message, endpoint_ptr const& endpoint) {
    completion_message msg(std::forward<completion_message>(message));
    msg.handle(endpoint);
}


template <bool realtime> void handle_b_alloc(ReceivedMessage const& msg, endpoint_ptr const& endpoint) {
    osc::ReceivedMessageArgumentIterator it = msg.ArgumentsBegin();
    osc::ReceivedMessageArgumentIterator end = msg.ArgumentsEnd();

    /* required args */
    osc::int32 bufnum = it->AsInt32();
    ++it;
    osc::int32 frames = it->AsInt32();
    ++it;

    /* optional args */
    osc::int32 channels = 1;
    if (it != end) {
        channels = it->AsInt32();
        ++it;
    }

    completion_message message;
    if (it != end)
        message = extract_completion_message(it);

    float samplerate;
    if (it != end) {
        samplerate = extract_float_argument(it);
        if (samplerate <= 0.0)
            samplerate = sc_factory->world.mSampleRate;
    } else
        samplerate = sc_factory->world.mSampleRate;

    cmd_dispatcher<realtime>::fire_system_callback([=, message = std::move(message)]() mutable {
        try {
            SndBuf* nrt_buf = sc_factory->get_nrt_buffer(bufnum);
            assert(nrt_buf != nullptr);
            sample* free_buf = nrt_buf->data; // cache old data!

            sc_factory->allocate_buffer(bufnum, frames, channels, samplerate);

            cmd_dispatcher<realtime>::fire_rt_callback([=, message = std::move(message)]() mutable {
                sc_factory->buffer_sync(bufnum);

                handle_completion_message(std::move(message), endpoint);

                cmd_dispatcher<realtime>::fire_io_callback([=] {
                    free_aligned(free_buf);
                    send_done_message(endpoint, "/b_alloc", bufnum);
                });
            });
        } catch (std::exception const& error) {
            report_failure(endpoint, error, "/b_alloc", bufnum);
            cmd_dispatcher<realtime>::free_in_rt_thread(std::move(message));
        }
    });
}


template <bool realtime> void handle_b_free(ReceivedMessage const& msg, endpoint_ptr const& endpoint) {
    osc::ReceivedMessageArgumentStream args = msg.ArgumentStream();

    osc::int32 bufnum;
    args >> bufnum;

    completion_message message = extract_completion_message(args);

    cmd_dispatcher<realtime>::fire_system_callback([=, message = std::move(message)]() mutable {
        sample* free_buf = sc_factory->get_nrt_buffer(bufnum)->data;

        sc_factory->buffer_free(bufnum);

        cmd_dispatcher<realtime>::fire_rt_callback([=, message = std::move(message)]() mutable {
            sc_factory->buffer_sync(bufnum);

            handle_completion_message(std::move(message), endpoint);

            cmd_dispatcher<realtime>::fire_io_callback([=] {
                free_aligned(free_buf);
                send_done_message(endpoint, "/b_free", bufnum);
            });
        });
    });
}


template <bool realtime> void handle_b_allocRead(ReceivedMessage const& msg, endpoint_ptr const& endpoint) {
    osc::ReceivedMessageArgumentStream args = msg.ArgumentStream();

    /* required args */
    osc::int32 bufnum;
    const char* filename_str;

    args >> bufnum >> filename_str;

    /* optional args */
    osc::int32 start = 0;
    osc::int32 frames = 0; // read until the end

    if (!args.Eos())
        args >> start;

    if (!args.Eos())
        args >> frames;

    completion_message message = extract_completion_message(args);
    movable_string filename(filename_str);

    cmd_dispatcher<realtime>::fire_system_callback(
        [=, filename = std::move(filename), message = std::move(message)]() mutable {
            sample* free_buf = sc_factory->get_nrt_buffer(bufnum)->data;

            try {
                sc_factory->buffer_alloc_read(bufnum, filename.c_str(), start, frames);

                cmd_dispatcher<realtime>::fire_rt_callback(
                    [=, filename = std::move(filename), message = std::move(message)]() mutable {
                        sc_factory->buffer_sync(bufnum);

                        handle_completion_message(std::move(message), endpoint);

                        consume(std::move(filename));

                        cmd_dispatcher<realtime>::fire_io_callback([=] {
                            free_aligned(free_buf);
                            send_done_message(endpoint, "/b_allocRead", bufnum);
                        });
                    });

            } catch (std::exception const& error) {
                cmd_dispatcher<realtime>::free_in_rt_thread(std::move(message), std::move(filename));
                report_failure(endpoint, error, "/b_allocRead", bufnum);
            }
        });
}


template <bool realtime> void handle_b_allocReadChannel(ReceivedMessage const& msg, endpoint_ptr const& endpoint) {
    osc::ReceivedMessageArgumentIterator arg = msg.ArgumentsBegin();
    osc::ReceivedMessageArgumentIterator end = msg.ArgumentsEnd();

    /* required args */
    osc::int32 bufnum = arg->AsInt32();
    arg++;
    const char* filename_str = arg->AsString();
    arg++;

    /* optional args */
    osc::int32 start = 0;
    if (arg != end) {
        start = arg->AsInt32();
        arg++;
    }
    osc::int32 frames = 0; // read until the end
    if (arg != end) {
        frames = arg->AsInt32();
        arg++;
    }

    size_t channel_args = 0;
    if (arg != end) {
        channel_args = msg.ArgumentCount() - 4; /* we already consumed 4 elements */
    }

    size_t channel_count = 0;
    sized_array<uint, rt_pool_allocator<uint>> channels(channel_args);

    // Any remaining int arguments are channels, followed by an optional
    // completion message.
    for (uint i = 0; i < channel_args; ++i) {
        if (arg->IsInt32()) {
            channels[i] = arg->AsInt32Unchecked();
            arg++;
            ++channel_count;
        }
    }

    /* we reached the message blob */
    completion_message message = extract_completion_message(arg);

    movable_array<uint32_t> channel_mapping(channels.data(), channel_count);
    movable_string filename(filename_str);

    cmd_dispatcher<realtime>::fire_system_callback([=, message = std::move(message),
                                                    channel_mapping = std::move(channel_mapping),
                                                    filename = std::move(filename)]() mutable {
        sample* free_buf = sc_factory->get_nrt_buffer(bufnum)->data;

        try {
            sc_factory->buffer_alloc_read_channels(bufnum, filename.c_str(), start, frames, channel_mapping.size(),
                                                   channel_mapping.data());

            cmd_dispatcher<realtime>::fire_rt_callback([=, message = std::move(message),
                                                        channel_mapping = std::move(channel_mapping),
                                                        filename = std::move(filename)]() mutable {
                sc_factory->buffer_sync(bufnum);

                handle_completion_message(std::move(message), endpoint);

                consume(std::move(channel_mapping));
                consume(std::move(filename));

                cmd_dispatcher<realtime>::fire_io_callback([=] {
                    free_aligned(free_buf);
                    send_done_message(endpoint, "/b_allocReadChannel", bufnum);
                });
            });
        } catch (std::exception const& error) {
            cmd_dispatcher<realtime>::free_in_rt_thread(std::move(message), std::move(channel_mapping),
                                                        std::move(filename));
            report_failure(endpoint, error, "/b_allocReadChannel", bufnum);
        }
    });
}

template <bool realtime> void handle_b_write(ReceivedMessage const& msg, endpoint_ptr const& endpoint) {
    static constexpr auto cmd_name = "/b_write";

    osc::ReceivedMessageArgumentIterator arg = msg.ArgumentsBegin();
    osc::ReceivedMessageArgumentIterator end = msg.ArgumentsEnd();

    /* required args */
    osc::int32 bufnum = arg->AsInt32();
    arg++;
    const char* filename_str = arg->AsString();
    arg++;
    const char* header_format_str = arg->AsString();
    arg++;
    const char* sample_format_str = arg->AsString();
    arg++;

    /* optional args */
    osc::int32 frames = -1;
    osc::int32 start = 0;
    osc::int32 leave_open = 0;

    completion_message message;

    if (arg != end) {
        if (!arg->IsInt32())
            fire_wrong_argument_exception(cmd_name);
        frames = arg->AsInt32Unchecked();
        arg++;
    } else
        goto fire_callback;

    if (arg != end) {
        if (!arg->IsInt32())
            fire_wrong_argument_exception(cmd_name);
        start = arg->AsInt32Unchecked();
        arg++;
    } else
        goto fire_callback;

    if (arg != end) {
        if (!arg->IsInt32())
            fire_wrong_argument_exception(cmd_name);
        leave_open = arg->AsInt32Unchecked();
        arg++;
    } else
        goto fire_callback;

    if (arg != end)
        message = extract_completion_message(arg);

fire_callback:
    movable_string filename(filename_str);
    movable_string header_format(header_format_str);
    movable_string sample_format(sample_format_str);

    cmd_dispatcher<realtime>::fire_system_callback([=, message = std::move(message), filename = std::move(filename),
                                                    header_format = std::move(header_format),
                                                    sample_format = std::move(sample_format)]() mutable {
        try {
            sc_factory->buffer_write(bufnum, filename.c_str(), header_format.c_str(), sample_format.c_str(), start,
                                     frames, leave_open);

            cmd_dispatcher<realtime>::fire_rt_callback([=, message = std::move(message), filename = std::move(filename),
                                                        header_format = std::move(header_format),
                                                        sample_format = std::move(sample_format)]() mutable {
                handle_completion_message(std::move(message), endpoint);

                consume(std::move(filename));
                consume(std::move(header_format));
                consume(std::move(sample_format));

                cmd_dispatcher<realtime>::fire_done_message(endpoint, cmd_name, bufnum);
            });
        } catch (std::exception const& error) {
            report_failure(endpoint, error, cmd_name, bufnum);
            cmd_dispatcher<realtime>::free_in_rt_thread(std::move(message), std::move(filename),
                                                        std::move(header_format), std::move(sample_format));
        }
    });
}

template <bool realtime> void handle_b_read(ReceivedMessage const& msg, endpoint_ptr const& endpoint) {
    static constexpr auto cmd_name = "/b_read";

    osc::ReceivedMessageArgumentIterator arg = msg.ArgumentsBegin();
    osc::ReceivedMessageArgumentIterator end = msg.ArgumentsEnd();

    /* required args */
    osc::int32 bufnum = arg->AsInt32();
    arg++;
    const char* filename_str = arg->AsString();
    arg++;

    /* optional args */
    osc::int32 start_file = 0;
    osc::int32 frames = -1;
    osc::int32 start_buffer = 0;
    osc::int32 leave_open = 0;

    completion_message message;

    if (arg != end) {
        if (!arg->IsInt32())
            fire_wrong_argument_exception(cmd_name);
        start_file = arg->AsInt32Unchecked();
        arg++;
    } else
        goto fire_callback;

    if (arg != end) {
        if (!arg->IsInt32())
            fire_wrong_argument_exception(cmd_name);
        frames = arg->AsInt32Unchecked();
        arg++;
    } else
        goto fire_callback;

    if (arg != end) {
        if (!arg->IsInt32())
            fire_wrong_argument_exception(cmd_name);
        start_buffer = arg->AsInt32Unchecked();
        arg++;
    } else
        goto fire_callback;

    if (arg != end) {
        if (!arg->IsInt32())
            fire_wrong_argument_exception(cmd_name);
        leave_open = arg->AsInt32Unchecked();
        arg++;
    } else
        goto fire_callback;

    if (arg != end)
        message = extract_completion_message(arg);

fire_callback:
    movable_string filename(filename_str);

    cmd_dispatcher<realtime>::fire_system_callback(
        [=, filename = std::move(filename), message = std::move(message)]() mutable {
            try {
                sc_factory->buffer_read(bufnum, filename.c_str(), start_file, frames, start_buffer, leave_open);

                cmd_dispatcher<realtime>::fire_rt_callback(
                    [=, filename = std::move(filename), message = std::move(message)]() mutable {
                        sc_factory->buffer_sync(bufnum);

                        handle_completion_message(std::move(message), endpoint);

                        consume(std::move(filename));

                        cmd_dispatcher<realtime>::fire_done_message(endpoint, cmd_name, bufnum);
                    });
            } catch (std::exception const& error) {
                report_failure(endpoint, error, cmd_name, bufnum);
                cmd_dispatcher<realtime>::free_in_rt_thread(std::move(message), std::move(filename));
            }
        });
}

template <bool realtime> void handle_b_readChannel(ReceivedMessage const& msg, endpoint_ptr const& endpoint) {
    static constexpr auto cmd_name = "/b_readChannel";

    osc::ReceivedMessageArgumentIterator arg = msg.ArgumentsBegin();
    osc::ReceivedMessageArgumentIterator end = msg.ArgumentsEnd();

    /* required args */
    osc::int32 bufnum = arg->AsInt32();
    arg++;
    const char* filename_str = arg->AsString();
    arg++;

    /* optional args */
    osc::int32 start_file = 0;
    osc::int32 frames = -1;
    osc::int32 start_buffer = 0;
    osc::int32 leave_open = 0;

    sized_array<uint32_t, rt_pool_allocator<uint32_t>> channel_mapping(msg.ArgumentCount()); /* larger than required */
    uint32_t channel_count = 0;

    completion_message message;

    if (arg != end) {
        if (!arg->IsInt32())
            fire_wrong_argument_exception(cmd_name);
        start_file = arg->AsInt32Unchecked();
        arg++;
    } else
        goto fire_callback;

    if (arg != end) {
        if (!arg->IsInt32())
            fire_wrong_argument_exception(cmd_name);
        frames = arg->AsInt32Unchecked();
        arg++;
    } else
        goto fire_callback;

    if (arg != end) {
        if (!arg->IsInt32())
            fire_wrong_argument_exception(cmd_name);
        start_buffer = arg->AsInt32Unchecked();
        arg++;
    } else
        goto fire_callback;

    if (arg != end) {
        if (!arg->IsInt32())
            fire_wrong_argument_exception(cmd_name);
        leave_open = arg->AsInt32Unchecked();
        arg++;
    } else
        goto fire_callback;

    while (arg != end) {
        if (arg->IsBlob()) {
            message = extract_completion_message(arg);
            goto fire_callback;
        } else if (arg->IsInt32()) {
            channel_mapping[channel_count++] = arg->AsInt32Unchecked();
            ++arg;
        } else
            fire_wrong_argument_exception(cmd_name);
    }

fire_callback:
    movable_string filename(filename_str);

    movable_array<uint32_t> channel_map(channel_mapping.data(), channel_count);

    cmd_dispatcher<realtime>::fire_system_callback([=, message = std::move(message), filename = std::move(filename),
                                                    channel_map = std::move(channel_map)]() mutable {
        try {
            sc_factory->buffer_read_channel(bufnum, filename.c_str(), start_file, frames, start_buffer, leave_open,
                                            channel_map.size(), channel_map.data());

            cmd_dispatcher<realtime>::fire_rt_callback([=, message = std::move(message), filename = std::move(filename),
                                                        channel_map = std::move(channel_map)]() mutable {
                sc_factory->buffer_sync(bufnum);

                handle_completion_message(std::move(message), endpoint);

                consume(std::move(filename));
                consume(std::move(channel_map));

                cmd_dispatcher<realtime>::fire_done_message(endpoint, cmd_name, bufnum);
            });
        } catch (std::exception const& error) {
            report_failure(endpoint, error, cmd_name, bufnum);
            cmd_dispatcher<realtime>::free_in_rt_thread(std::move(filename), std::move(channel_map),
                                                        std::move(message));
        }
    });
}

template <bool realtime> void handle_b_zero(ReceivedMessage const& msg, endpoint_ptr const& endpoint) {
    osc::ReceivedMessageArgumentStream args = msg.ArgumentStream();

    osc::int32 bufnum;
    args >> bufnum;
    completion_message message = extract_completion_message(args);

    cmd_dispatcher<realtime>::fire_system_callback([=, message = std::move(message)]() mutable {
        sc_factory->buffer_zero(bufnum);
        cmd_dispatcher<realtime>::fire_rt_callback([=, message = std::move(message)]() mutable {
            sc_factory->increment_write_updates(bufnum);
            handle_completion_message(std::move(message), endpoint);
            cmd_dispatcher<realtime>::fire_done_message(endpoint, "/b_zero", bufnum);
        });
    });
}

void handle_b_set(ReceivedMessage const& msg) {
    osc::ReceivedMessageArgumentIterator it = msg.ArgumentsBegin();
    osc::ReceivedMessageArgumentIterator end = msg.ArgumentsEnd();
    verify_argument(it, end);
    osc::int32 bufnum = it->AsInt32();
    ++it;

    SndBuf* buf = sc_factory->get_buffer(bufnum);
    sample* data = buf->data;
    if (data == nullptr) {
        log_printf("/b_set called on unallocated buffer\n");
        return;
    }

    const uint32_t buf_samples = buf->samples;

    while (it != end) {
        uint32_t index = it->AsInt32();
        ++it;
        float value = extract_float_argument(it++);
        if (index < buf_samples)
            data[index] = value;
    }
}

void handle_b_setn(ReceivedMessage const& msg) {
    osc::ReceivedMessageArgumentIterator it = msg.ArgumentsBegin();
    osc::ReceivedMessageArgumentIterator end = msg.ArgumentsEnd();
    verify_argument(it, end);
    osc::int32 bufnum = it->AsInt32();
    ++it;

    SndBuf* buf = sc_factory->get_buffer(bufnum);
    sample* data = buf->data;
    if (data == nullptr) {
        log_printf("/b_setn called on unallocated buffer\n");
        return;
    }

    const uint32_t buf_samples = buf->samples;

    while (it != end) {
        uint32_t start = it->AsInt32();
        ++it;
        verify_argument(it, end);
        int32_t count = it->AsInt32();
        if (count < 0) {
            log_printf("/b_setn: bad count argument (%d)\n", count);
        }
        ++it;

        for (uint32_t i = 0; i < (uint32_t)count; ++i) {
            verify_argument(it, end);
            float value = extract_float_argument(it++);
            uint32_t index = start + i;
            if (index < buf_samples)
                data[index] = value;
        }
    }
}

void handle_b_setSampleRate(ReceivedMessage const& msg) {
    osc::ReceivedMessageArgumentIterator it = msg.ArgumentsBegin();
    osc::ReceivedMessageArgumentIterator end = msg.ArgumentsEnd();
    verify_argument(it, end);
    osc::int32 bufnum = it->AsInt32();
    ++it;

    SndBuf* buf = sc_factory->get_buffer(bufnum);
    SndBuf* nrt_buf = sc_factory->get_nrt_buffer(bufnum);
    if (buf->data == nullptr) {
        log_printf("/b_setSampleRate called on unallocated buffer\n");
        return;
    }

    auto samplerate = extract_float_argument(it);
    buf->samplerate = samplerate > 0.0 ? samplerate : sc_factory->world.mSampleRate;
    buf->sampledur = 1.0 / buf->samplerate;
    // NOTE: this is not really thread-safe! The only alternative would be not
    // updating the NRT mirror. Currently, we don't really *use* the sample rate
    // in NRT code, so this should be fine. On the other hand, it doesn't feel
    // right not to keep the two structures in sync...
    nrt_buf->samplerate = buf->samplerate;
    nrt_buf->sampledur = buf->sampledur;
}

void handle_b_fill(ReceivedMessage const& msg) {
    osc::ReceivedMessageArgumentIterator it = msg.ArgumentsBegin();
    osc::ReceivedMessageArgumentIterator end = msg.ArgumentsEnd();
    verify_argument(it, end);
    osc::int32 bufnum = it->AsInt32();
    ++it;

    SndBuf* buf = sc_factory->get_buffer(bufnum);
    sample* data = buf->data;
    if (data == nullptr) {
        log_printf("/b_fill called on unallocated buffer\n");
        return;
    }

    const int32_t buf_samples = buf->samples; // signed int, see below!

    while (it != end) {
        osc::int32 index = it->AsInt32();
        ++it;
        verify_argument(it, end);
        osc::int32 count = it->AsInt32();
        ++it;
        verify_argument(it, end);
        float value = extract_float_argument(it++);

        count = std::min(count, buf_samples - index);
        if (count > 0)
            std::fill(data, data + count, value);
    }
}

template <bool realtime> void handle_b_query(ReceivedMessage const& msg, endpoint_ptr const& endpoint) {
    // <buffer number> (int32), <frames> (int32), <channels> (int32), <samplerate> (float32)
    const size_t elem_size = 3 * sizeof(int) + sizeof(float);

    osc::ReceivedMessageArgumentStream args = msg.ArgumentStream();
    size_t arg_count = msg.ArgumentCount();

    size_t size = elem_size * arg_count + 128; /* should be more than required */
    sized_array<char, rt_pool_allocator<char>> buffer(size);

    osc::OutboundPacketStream p(buffer.data(), buffer.size());
    p << osc::BeginMessage("/b_info");

    while (!args.Eos()) {
        osc::int32 bufnum;
        args >> bufnum;

        SndBuf* buf = sc_factory->get_buffer(bufnum);

        p << bufnum << osc::int32(buf->frames) << osc::int32(buf->channels) << float(buf->samplerate);
    }

    p << osc::EndMessage;

    movable_array<char> message(p.Data(), p.Size());
    cmd_dispatcher<realtime>::fire_message(endpoint, std::move(message));
}


template <bool realtime> void handle_b_close(ReceivedMessage const& msg, endpoint_ptr const& endpoint) {
    osc::ReceivedMessageArgumentStream args = msg.ArgumentStream();
    osc::int32 bufnum;
    args >> bufnum;

    completion_message message = extract_completion_message(args);
    cmd_dispatcher<realtime>::fire_system_callback([=, message = std::move(message)]() mutable {
        sc_factory->buffer_close(bufnum);

        cmd_dispatcher<realtime>::fire_rt_callback([=, message = std::move(message)]() mutable {
            handle_completion_message(std::move(message), endpoint);
            cmd_dispatcher<realtime>::fire_done_message(endpoint, "/b_close", bufnum);
        });
    });
}

template <bool realtime> void handle_b_get(ReceivedMessage const& msg, endpoint_ptr const& endpoint) {
    osc::ReceivedMessageArgumentStream args = msg.ArgumentStream();

    // <index> (int32), <value> (float32) + typetags
    const size_t elem_size = sizeof(int32) + sizeof(float) + 2;
    const size_t index_count = msg.ArgumentCount() - 1;
    const size_t alloc_size = index_count * elem_size + 128; // extra space for address, bufnum and padding

    sized_array<char, rt_pool_allocator<char>> buffer(alloc_size);

    osc::int32 bufnum;
    args >> bufnum;

    const SndBuf* buf = sc_factory->get_buffer(bufnum);
    const sample* data = buf->data;
    if (data == nullptr) {
        log_printf("/b_get called on unallocated buffer\n");
        return;
    }

    const int32_t buf_samples = buf->samples; // signed int, see below!

    osc::OutboundPacketStream p(buffer.data(), buffer.size());
    p << osc::BeginMessage("/b_set") << bufnum;

    while (!args.Eos()) {
        // use original (signed) value because we pass it to the reply
        osc::int32 index;
        args >> index;
        p << index;

        if (index >= 0 && index < buf_samples)
            p << data[index];
        else
            p << 0.f;
    }

    p << osc::EndMessage;

    movable_array<char> message(p.Data(), p.Size());
    cmd_dispatcher<realtime>::fire_message(endpoint, std::move(message));
}

template <bool realtime> void handle_b_getn(ReceivedMessage const& msg, endpoint_ptr const& endpoint) {
    osc::ReceivedMessageArgumentStream args = msg.ArgumentStream();

    osc::int32 bufnum;
    args >> bufnum;

    const SndBuf* buf = sc_factory->get_buffer(bufnum);
    const sample* data = buf->data;
    if (data == nullptr) {
        log_printf("/b_getn called on unallocated buffer\n");
        return;
    }

    const uint32_t buf_samples = buf->samples;

    using getn_pair = std::pair<osc::int32, osc::int32>;
    std::vector<getn_pair, rt_pool_allocator<getn_pair>> return_args;
    return_args.reserve(4);
    std::vector<float, rt_pool_allocator<sample>> return_samples;
    return_samples.reserve(16);

    while (!args.Eos()) {
        // use original (signed) value because we pass it to the reply
        osc::int32 start, count;
        args >> start >> count;
        if (count < 0) {
            log_printf("/b_getn: bad count argument (%d)\n", count);
            return;
        }
        return_args.emplace_back(start, count);

        for (int32_t i = 0; i < count; ++i) {
            uint32_t index = start + i;
            if (index < buf_samples)
                return_samples.push_back(data[index]);
            else
                return_samples.push_back(0.f);
        }
    }

    size_t alloc_size = 128; // includes padding for typetag string
    for (auto& [start, count] : return_args) {
        assert(count >= 0);
        // start (int32), count (int32), data (float)... + typetags
        alloc_size += 2 * (sizeof(int) + 1) + count * (sizeof(float) + 1);
    }

    sized_array<char, rt_pool_allocator<char>> buffer(alloc_size);

    osc::OutboundPacketStream p(buffer.data(), buffer.size());
    p << osc::BeginMessage("/b_setn") << bufnum;

    const float* samples = return_samples.data();
    for (auto& [start, count] : return_args) {
        assert(count >= 0);
        assert((samples + count - return_samples.data()) <= return_samples.size());

        p << osc::int32(start) << osc::int32(count);

        for (int32_t i = 0; i < count; ++i)
            p << samples[i];

        samples += count;
    }

    p << osc::EndMessage;

    movable_array<char> message(p.Data(), p.Size());
    cmd_dispatcher<realtime>::fire_message(endpoint, std::move(message));
}


template <bool realtime> void handle_b_gen(ReceivedMessage const& msg, size_t msg_size, endpoint_ptr const& endpoint) {
    int skip_bytes = addr_pattern_size(msg); // skip address pattern
    movable_array<char> cmd(msg.AddressPattern() + skip_bytes, msg_size - skip_bytes);

    cmd_dispatcher<realtime>::fire_system_callback([=, message = std::move(cmd)]() mutable {
        sc_msg_iter msg(message.size(), message.data());

        char nextTag = msg.nextTag();
        if (nextTag != 'i') {
            printf("/b_gen handler: invalid buffer index type %c\n", nextTag);
            return;
        }
        osc::int32 bufnum = msg.geti();

        const char* generator = (const char*)msg.gets();
        if (!generator) {
            if (nextTag += 'i') {
                printf("/b_gen handler: invalid bufgen name\n");
                return;
            }
        }

        sample* free_buf = sc_factory->buffer_generate(bufnum, generator, msg);

        cmd_dispatcher<realtime>::fire_rt_callback([=, message = std::move(message)]() mutable {
            consume(std::move(message));
            sc_factory->buffer_sync(bufnum);

            cmd_dispatcher<realtime>::fire_io_callback([=] {
                free_aligned(free_buf);
                send_done_message(endpoint, "/b_gen", bufnum);
            });
        });
    });
}


void handle_c_set(ReceivedMessage const& msg) {
    osc::ReceivedMessageArgumentIterator it = msg.ArgumentsBegin();

    while (it != msg.ArgumentsEnd()) {
        osc::int32 bus_index = it->AsInt32();
        ++it;
        if (it == msg.ArgumentsEnd())
            return;

        float value = extract_float_argument(it++);

        sc_factory->controlbus_set(bus_index, value);
    }
}

void handle_c_setn(ReceivedMessage const& msg) {
    osc::ReceivedMessageArgumentIterator it = msg.ArgumentsBegin();

    while (it != msg.ArgumentsEnd()) {
        osc::int32 bus_index, bus_count;
        bus_index = it->AsInt32();
        ++it;
        bus_count = it->AsInt32();
        ++it;

        for (int i = 0; i != bus_count; ++i) {
            float value = extract_float_argument(it++);
            sc_factory->controlbus_set(bus_index + i, value);
        }
    }
}

void handle_c_fill(ReceivedMessage const& msg) {
    osc::ReceivedMessageArgumentIterator it = msg.ArgumentsBegin();

    while (it != msg.ArgumentsEnd()) {
        osc::int32 bus_index, bus_count;
        bus_index = it->AsInt32();
        ++it;
        bus_count = it->AsInt32();
        ++it;
        float value = extract_float_argument(it++);
        sc_factory->controlbus_fill(bus_index, bus_count, value);
    }
}

template <bool realtime> void handle_c_get(ReceivedMessage const& msg, endpoint_ptr const& endpoint) {
    osc::ReceivedMessageArgumentStream args = msg.ArgumentStream();
    // <index> (int32), <value> (float32) + typetags
    const size_t elem_size = sizeof(int32) + sizeof(float) + 2;
    const size_t index_count = msg.ArgumentCount();
    const size_t alloc_size = index_count * elem_size + 128; // extra space for address and padding

    sized_array<char, rt_pool_allocator<char>> buffer(alloc_size);

    osc::OutboundPacketStream p(buffer.data(), buffer.size());
    p << osc::BeginMessage("/c_set");

    while (!args.Eos()) {
        osc::int32 index;
        args >> index;

        p << index << sc_factory->controlbus_get(index);
    }

    p << osc::EndMessage;

    movable_array<char> message(p.Data(), p.Size());
    cmd_dispatcher<realtime>::fire_message(endpoint, std::move(message));
}

template <bool realtime> void handle_c_getn(ReceivedMessage const& msg, endpoint_ptr const& endpoint) {
    osc::ReceivedMessageArgumentStream args = msg.ArgumentStream();

    size_t alloc_size = 128; // extra space for pattern and padding
    while (!args.Eos()) {
        osc::int32 index, count;
        args >> index >> count;
        if (count < 0) {
            log_printf("/c_getn: bad count argument (%d)\n", count);
            return;
        }
        // <index> (int32), <count> (int32), <values...> (float32) + typetags
        alloc_size += 2 * sizeof(int32) + count * sizeof(float) + count + 2;
    }

    sized_array<char, rt_pool_allocator<char>> buffer(alloc_size);

    osc::OutboundPacketStream p(buffer.data(), buffer.size());
    p << osc::BeginMessage("/c_setn");

    args = msg.ArgumentStream(); // rewind
    while (!args.Eos()) {
        osc::int32 index, count;
        args >> index >> count;
        p << index << count;

        for (int i = 0; i < count; ++i) {
            float value = sc_factory->controlbus_get(index + i);
            p << value;
        }
    }

    p << osc::EndMessage;

    movable_array<char> message(p.Data(), p.Size());
    cmd_dispatcher<realtime>::fire_message(endpoint, std::move(message));
}

static std::vector<sc_synth_definition_ptr> wrapSynthdefs(std::vector<sc_synthdef>&& synthdefs) {
    std::vector<sc_synth_definition_ptr> wrappedSynthdefs;
    wrappedSynthdefs.reserve(synthdefs.size());

    for (sc_synthdef& synthdef : synthdefs) {
        sc_synth_definition_ptr ptr(new sc_synth_definition(std::move(synthdef)));
        wrappedSynthdefs.emplace_back(std::move(ptr));
    }

    return wrappedSynthdefs;
}

template <bool realtime> void handle_d_recv(ReceivedMessage const& msg, endpoint_ptr const& endpoint) {
    const void* synthdef_data;
    osc::osc_bundle_element_size_t synthdef_size;

    osc::ReceivedMessageArgumentIterator args = msg.ArgumentsBegin();

    args->AsBlob(synthdef_data, synthdef_size);
    ++args;

    movable_array<char> def((const char*)synthdef_data, synthdef_size);

    completion_message message = extract_completion_message(args);

    cmd_dispatcher<realtime>::fire_system_callback([=, def = std::move(def), message = std::move(message)]() mutable {
        std::vector<sc_synth_definition_ptr> wrappedSynthdefs =
            wrapSynthdefs(read_synthdefs(def.data(), def.data() + def.size()));

        cmd_dispatcher<realtime>::fire_rt_callback([=, def = std::move(def), message = std::move(message),
                                                    wrappedSynthdefs = std::move(wrappedSynthdefs)]() mutable {
            for (sc_synth_definition_ptr& definition : wrappedSynthdefs)
                instance->register_definition(std::move(definition));

            handle_completion_message(std::move(message), endpoint);
            consume(std::move(def));

            cmd_dispatcher<realtime>::fire_io_callback([=, wrappedSynthdefs = std::move(wrappedSynthdefs)] {
                consume(std::move(wrappedSynthdefs));
                send_done_message(endpoint, "/d_recv");
            });
        });
    });
}


template <bool realtime> void handle_d_load(ReceivedMessage const& msg, endpoint_ptr const& endpoint) {
    osc::ReceivedMessageArgumentIterator args = msg.ArgumentsBegin();
    const char* path = args->AsString();
    args++;
    completion_message message = extract_completion_message(args);
    movable_string path_string(path);

    cmd_dispatcher<realtime>::fire_system_callback(
        [=, message = std::move(message), path_string = std::move(path_string)]() mutable {
            /* TODO: we need to implement some file name pattern matching */
            std::vector<sc_synth_definition_ptr> wrappedSynthdefs =
                wrapSynthdefs(sc_read_synthdefs_file(path_string.c_str()));

            cmd_dispatcher<realtime>::fire_rt_callback([=, message = std::move(message),
                                                        path_string = std::move(path_string),
                                                        wrappedSynthdefs = std::move(wrappedSynthdefs)]() mutable {
                for (sc_synth_definition_ptr& definition : wrappedSynthdefs)
                    instance->register_definition(std::move(definition));

                handle_completion_message(std::move(message), endpoint);
                consume(std::move(path_string));

                cmd_dispatcher<realtime>::fire_io_callback([=, wrappedSynthdefs = std::move(wrappedSynthdefs)] {
                    consume(std::move(wrappedSynthdefs));
                    send_done_message(endpoint, "/d_load");
                });
            });
        });
}


template <bool realtime> void handle_d_loadDir(ReceivedMessage const& msg, endpoint_ptr const& endpoint) {
    osc::ReceivedMessageArgumentStream args = msg.ArgumentStream();
    const char* path;

    args >> path;
    completion_message message = extract_completion_message(args);
    movable_string path_string(path);

    cmd_dispatcher<realtime>::fire_system_callback(
        [=, message = std::move(message), path_string = std::move(path_string)]() mutable {
            std::vector<sc_synth_definition_ptr> wrappedSynthdefs =
                wrapSynthdefs(sc_read_synthdefs_dir(path_string.c_str()));

            cmd_dispatcher<realtime>::fire_rt_callback([=, message = std::move(message),
                                                        path_string = std::move(path_string),
                                                        wrappedSynthdefs = std::move(wrappedSynthdefs)]() mutable {
                for (sc_synth_definition_ptr& definition : wrappedSynthdefs)
                    instance->register_definition(std::move(definition));

                handle_completion_message(std::move(message), endpoint);
                consume(std::move(path_string));

                cmd_dispatcher<realtime>::fire_io_callback([=, wrappedSynthdefs = std::move(wrappedSynthdefs)] {
                    consume(std::move(wrappedSynthdefs));
                    send_done_message(endpoint, "/d_loadDir");
                });
            });
        });
}


void handle_d_free(ReceivedMessage const& msg) {
    osc::ReceivedMessageArgumentStream args = msg.ArgumentStream();

    while (!args.Eos()) {
        const char* defname;
        args >> defname;

        instance->remove_definition(defname);
    }
}

void insert_parallel_group(int node_id, int action, int target_id) {
    if (node_id == -1)
        node_id = instance->generate_node_id();
    else if (!check_node_id(node_id))
        return;

    server_node* target = find_node(target_id);
    if (!target)
        return;

    node_position_constraint pos(target, node_position(action));
    if (!node_position_sanity_check(pos))
        return;

    instance->add_parallel_group(node_id, pos);
    last_generated = node_id;
}

void handle_p_new(ReceivedMessage const& msg) {
    osc::ReceivedMessageArgumentStream args = msg.ArgumentStream();

    while (!args.Eos()) {
        osc::int32 id, action, target;
        args >> id >> action >> target;

        insert_parallel_group(id, action, target);
    }
}

void handle_u_cmd(ReceivedMessage const& msg, int size, endpoint_ptr const& endpoint) {
    int skip_bytes = addr_pattern_size(msg); // skip address pattern
    sc_msg_iter args(size - skip_bytes, msg.AddressPattern() + skip_bytes);

    int node_id = args.geti();

    server_node* target_synth = find_node(node_id);

    if (target_synth == nullptr || target_synth->is_group())
        return;

    sc_synth* synth = static_cast<sc_synth*>(target_synth);

    int ugen_index = args.geti();
    const char* cmd_name = args.gets();

    synth->apply_unit_cmd(cmd_name, ugen_index, &args, endpoint);
}

void handle_cmd(ReceivedMessage const& msg, int size, endpoint_ptr const& endpoint) {
    int skip_bytes = addr_pattern_size(msg); // skip address pattern
    sc_msg_iter args(size - skip_bytes, msg.AddressPattern() + skip_bytes);

    const char* cmd = args.gets();

    sc_factory->run_cmd_plugin(&sc_factory->world, cmd, &args, endpoint);
}

} /* namespace */

template <bool realtime>
void sc_osc_handler::handle_message_int_address(ReceivedMessage const& message, size_t msg_size,
                                                endpoint_ptr const& endpoint) {
    uint32_t address = message.AddressPatternAsUInt32();

    switch (address) {
    case cmd_none:
        break;

    case cmd_quit:
        handle_quit<realtime>(endpoint);
        break;

    case cmd_s_new:
        handle_s_new(message);
        break;

    case cmd_s_noid:
        handle_s_noid(message);
        break;

    case cmd_s_get:
        handle_s_get<realtime>(message, msg_size, endpoint);
        break;

    case cmd_s_getn:
        handle_s_getn<realtime>(message, msg_size, endpoint);
        break;

    case cmd_notify:
        handle_notify<realtime>(message, endpoint);
        break;

    case cmd_status:
        handle_status<realtime>(endpoint);
        break;

    case cmd_dumpOSC:
        handle_dumpOSC(message);
        break;

    case cmd_sync:
        handle_sync<realtime>(message, endpoint);
        break;

    case cmd_clearSched:
        handle_clearSched();
        break;

    case cmd_error:
        handle_error(message);
        break;

    case cmd_g_new:
        handle_g_new(message);
        break;

    case cmd_g_head:
        handle_g_head_or_tail<head>(message);
        break;

    case cmd_g_tail:
        handle_g_head_or_tail<tail>(message);
        break;

    case cmd_g_freeAll:
        handle_g_freeall(message);
        break;

    case cmd_g_deepFree:
        handle_g_deepFree(message);
        break;

    case cmd_g_queryTree:
        handle_g_queryTree<realtime>(message, endpoint);
        break;

    case cmd_g_dumpTree:
        handle_g_dumpTree(message);
        break;

    case cmd_n_free:
        handle_n_free(message);
        break;

    case cmd_n_set:
        handle_n_set(message);
        break;

    case cmd_n_setn:
        handle_n_setn(message);
        break;

    case cmd_n_fill:
        handle_n_fill(message);
        break;

    case cmd_n_map:
        handle_n_map(message);
        break;

    case cmd_n_mapn:
        handle_n_mapn(message);
        break;

    case cmd_n_mapa:
        handle_n_mapa(message);
        break;

    case cmd_n_mapan:
        handle_n_mapan(message);
        break;

    case cmd_n_query:
        handle_n_query<realtime>(message, endpoint);
        break;

    case cmd_n_order:
        handle_n_order(message);
        break;

    case cmd_n_run:
        handle_n_run(message);
        break;

    case cmd_n_before:
        handle_n_before_or_after<before>(message);
        break;

    case cmd_n_after:
        handle_n_before_or_after<after>(message);
        break;

    case cmd_n_trace:
        handle_n_trace(message);
        break;

    case cmd_b_alloc:
        handle_b_alloc<realtime>(message, endpoint);
        break;

    case cmd_u_cmd:
        handle_u_cmd(message, msg_size, endpoint);
        break;

    case cmd_b_free:
        handle_b_free<realtime>(message, endpoint);
        break;

    case cmd_b_allocRead:
        handle_b_allocRead<realtime>(message, endpoint);
        break;

    case cmd_b_allocReadChannel:
        handle_b_allocReadChannel<realtime>(message, endpoint);
        break;

    case cmd_b_read:
        handle_b_read<realtime>(message, endpoint);
        break;

    case cmd_b_readChannel:
        handle_b_readChannel<realtime>(message, endpoint);
        break;

    case cmd_b_write:
        handle_b_write<realtime>(message, endpoint);
        break;

    case cmd_b_zero:
        handle_b_zero<realtime>(message, endpoint);
        break;

    case cmd_b_set:
        handle_b_set(message);
        break;

    case cmd_b_setn:
        handle_b_setn(message);
        break;

    case cmd_b_setSampleRate:
        handle_b_setSampleRate(message);
        break;

    case cmd_b_fill:
        handle_b_fill(message);
        break;

    case cmd_b_query:
        handle_b_query<realtime>(message, endpoint);
        break;

    case cmd_b_get:
        handle_b_get<realtime>(message, endpoint);
        break;

    case cmd_b_getn:
        handle_b_getn<realtime>(message, endpoint);
        break;

    case cmd_b_gen:
        handle_b_gen<realtime>(message, msg_size, endpoint);
        break;

    case cmd_b_close:
        handle_b_close<realtime>(message, endpoint);
        break;

    case cmd_c_set:
        handle_c_set(message);
        break;

    case cmd_c_setn:
        handle_c_setn(message);
        break;

    case cmd_c_fill:
        handle_c_fill(message);
        break;

    case cmd_c_get:
        handle_c_get<realtime>(message, endpoint);
        break;

    case cmd_c_getn:
        handle_c_getn<realtime>(message, endpoint);
        break;

    case cmd_d_recv:
        handle_d_recv<realtime>(message, endpoint);
        break;

    case cmd_d_load:
        handle_d_load<realtime>(message, endpoint);
        break;

    case cmd_d_loadDir:
        handle_d_loadDir<realtime>(message, endpoint);
        break;

    case cmd_d_free:
        handle_d_free(message);
        break;

    case cmd_p_new:
        handle_p_new(message);
        break;

    case cmd_cmd:
        handle_cmd(message, msg_size, endpoint);
        break;

    case cmd_version:
        handle_version<realtime>(endpoint);
        break;

    case cmd_rtMemoryStatus:
        handle_rtMemoryStatus<realtime>(endpoint);
        break;

    default:
        handle_unhandled_message(message);
    }
}

namespace {

template <bool realtime>
void dispatch_group_commands(const char* address, ReceivedMessage const& message, endpoint_ptr const& endpoint) {
    assert(address[1] == 'g');
    assert(address[2] == '_');

    if (strcmp(address + 3, "new") == 0) {
        handle_g_new(message);
        return;
    }
    if (strcmp(address + 3, "head") == 0) {
        handle_g_head_or_tail<head>(message);
        return;
    }
    if (strcmp(address + 3, "tail") == 0) {
        handle_g_head_or_tail<tail>(message);
        return;
    }
    if (strcmp(address + 3, "freeAll") == 0) {
        handle_g_freeall(message);
        return;
    }
    if (strcmp(address + 3, "deepFree") == 0) {
        handle_g_deepFree(message);
        return;
    }
    if (strcmp(address + 3, "queryTree") == 0) {
        handle_g_queryTree<realtime>(message, endpoint);
        return;
    }

    if (strcmp(address + 3, "dumpTree") == 0) {
        handle_g_dumpTree(message);
        return;
    }
}

template <bool realtime>
void dispatch_node_commands(const char* address, ReceivedMessage const& message, endpoint_ptr const& endpoint) {
    assert(address[1] == 'n');
    assert(address[2] == '_');

    if (strcmp(address + 3, "free") == 0) {
        handle_n_free(message);
        return;
    }

    if (strcmp(address + 3, "set") == 0) {
        handle_n_set(message);
        return;
    }

    if (strcmp(address + 3, "setn") == 0) {
        handle_n_setn(message);
        return;
    }

    if (strcmp(address + 3, "fill") == 0) {
        handle_n_fill(message);
        return;
    }

    if (strcmp(address + 3, "map") == 0) {
        handle_n_map(message);
        return;
    }

    if (strcmp(address + 3, "mapn") == 0) {
        handle_n_mapn(message);
        return;
    }

    if (strcmp(address + 3, "mapa") == 0) {
        handle_n_mapa(message);
        return;
    }

    if (strcmp(address + 3, "mapan") == 0) {
        handle_n_mapan(message);
        return;
    }

    if (strcmp(address + 3, "run") == 0) {
        handle_n_run(message);
        return;
    }

    if (strcmp(address + 3, "before") == 0) {
        handle_n_before_or_after<before>(message);
        return;
    }

    if (strcmp(address + 3, "after") == 0) {
        handle_n_before_or_after<after>(message);
        return;
    }

    if (strcmp(address + 3, "order") == 0) {
        handle_n_order(message);
        return;
    }

    if (strcmp(address + 3, "query") == 0) {
        handle_n_query<realtime>(message, endpoint);
        return;
    }

    if (strcmp(address + 3, "trace") == 0) {
        handle_n_trace(message);
        return;
    }
}

template <bool realtime>
void dispatch_buffer_commands(const char* address, ReceivedMessage const& message, size_t msg_size,
                              endpoint_ptr const& endpoint) {
    assert(address[1] == 'b');
    assert(address[2] == '_');

    if (strcmp(address + 3, "alloc") == 0) {
        handle_b_alloc<realtime>(message, endpoint);
        return;
    }

    if (strcmp(address + 3, "free") == 0) {
        handle_b_free<realtime>(message, endpoint);
        return;
    }

    if (strcmp(address + 3, "allocRead") == 0) {
        handle_b_allocRead<realtime>(message, endpoint);
        return;
    }
    if (strcmp(address + 3, "allocReadChannel") == 0) {
        handle_b_allocReadChannel<realtime>(message, endpoint);
        return;
    }

    if (strcmp(address + 3, "read") == 0) {
        handle_b_read<realtime>(message, endpoint);
        return;
    }

    if (strcmp(address + 3, "readChannel") == 0) {
        handle_b_readChannel<realtime>(message, endpoint);
        return;
    }

    if (strcmp(address + 3, "write") == 0) {
        handle_b_write<realtime>(message, endpoint);
        return;
    }

    if (strcmp(address + 3, "zero") == 0) {
        handle_b_zero<realtime>(message, endpoint);
        return;
    }

    if (strcmp(address + 3, "set") == 0) {
        handle_b_set(message);
        return;
    }

    if (strcmp(address + 3, "setn") == 0) {
        handle_b_setn(message);
        return;
    }

    if (strcmp(address + 3, "setSampleRate") == 0) {
        handle_b_setSampleRate(message);
        return;
    }

    if (strcmp(address + 3, "fill") == 0) {
        handle_b_fill(message);
        return;
    }

    if (strcmp(address + 3, "query") == 0) {
        handle_b_query<realtime>(message, endpoint);
        return;
    }

    if (strcmp(address + 3, "get") == 0) {
        handle_b_get<realtime>(message, endpoint);
        return;
    }

    if (strcmp(address + 3, "getn") == 0) {
        handle_b_getn<realtime>(message, endpoint);
        return;
    }

    if (strcmp(address + 3, "gen") == 0) {
        handle_b_gen<realtime>(message, msg_size, endpoint);
        return;
    }

    if (strcmp(address + 3, "close") == 0) {
        handle_b_close<realtime>(message, endpoint);
        return;
    }
}

template <bool realtime>
void dispatch_control_bus_commands(const char* address, ReceivedMessage const& message, endpoint_ptr const& endpoint) {
    assert(address[1] == 'c');
    assert(address[2] == '_');

    if (strcmp(address + 3, "set") == 0) {
        handle_c_set(message);
        return;
    }

    if (strcmp(address + 3, "setn") == 0) {
        handle_c_setn(message);
        return;
    }

    if (strcmp(address + 3, "fill") == 0) {
        handle_c_fill(message);
        return;
    }

    if (strcmp(address + 3, "get") == 0) {
        handle_c_get<realtime>(message, endpoint);
        return;
    }

    if (strcmp(address + 3, "getn") == 0) {
        handle_c_getn<realtime>(message, endpoint);
        return;
    }
}

template <bool realtime>
void dispatch_synthdef_commands(const char* address, ReceivedMessage const& message, endpoint_ptr const& endpoint) {
    assert(address[1] == 'd');
    assert(address[2] == '_');

    if (strcmp(address + 3, "recv") == 0) {
        handle_d_recv<realtime>(message, endpoint);
        return;
    }

    if (strcmp(address + 3, "load") == 0) {
        handle_d_load<realtime>(message, endpoint);
        return;
    }

    if (strcmp(address + 3, "loadDir") == 0) {
        handle_d_loadDir<realtime>(message, endpoint);
        return;
    }

    if (strcmp(address + 3, "free") == 0) {
        handle_d_free(message);
        return;
    }
}

template <bool realtime>
void dispatch_synth_commands(const char* address, ReceivedMessage const& message, size_t msg_size,
                             endpoint_ptr const& endpoint) {
    assert(address[1] == 's');
    assert(address[2] == '_');

    if (strcmp(address + 3, "new") == 0) {
        handle_s_new(message);
        return;
    }

    if (strcmp(address + 3, "noid") == 0) {
        handle_s_noid(message);
        return;
    }

    if (strcmp(address + 3, "get") == 0) {
        handle_s_get<realtime>(message, msg_size, endpoint);
        return;
    }

    if (strcmp(address + 3, "getn") == 0) {
        handle_s_getn<realtime>(message, msg_size, endpoint);
        return;
    }
}

} /* namespace */

template <bool realtime>
void sc_osc_handler::handle_message_sym_address(ReceivedMessage const& message, size_t msg_size,
                                                endpoint_ptr const& endpoint) {
    const char* address = message.AddressPattern();

    /* scsynth doesn't require the leading / */
    if (address[0] != '/')
        address -= 1;

    if (address[2] == '_') {
        if (address[1] == 'g') {
            dispatch_group_commands<realtime>(address, message, endpoint);
            return;
        }

        if (address[1] == 'n') {
            dispatch_node_commands<realtime>(address, message, endpoint);
            return;
        }

        if (address[1] == 'b') {
            dispatch_buffer_commands<realtime>(address, message, msg_size, endpoint);
            return;
        }

        if (address[1] == 'c') {
            dispatch_control_bus_commands<realtime>(address, message, endpoint);
            return;
        }

        if (address[1] == 'd') {
            dispatch_synthdef_commands<realtime>(address, message, endpoint);
            return;
        }

        if (address[1] == 's') {
            dispatch_synth_commands<realtime>(address, message, msg_size, endpoint);
            return;
        }
    }

    if (strcmp(address + 1, "p_new") == 0) {
        handle_p_new(message);
        return;
    }

    if (strcmp(address + 1, "u_cmd") == 0) {
        handle_u_cmd(message, msg_size, endpoint);
        return;
    }

    if (strcmp(address + 1, "status") == 0) {
        handle_status<realtime>(endpoint);
        return;
    }

    if (strcmp(address + 1, "sync") == 0) {
        handle_sync<realtime>(message, endpoint);
        return;
    }

    if (strcmp(address + 1, "quit") == 0) {
        handle_quit<realtime>(endpoint);
        return;
    }

    if (strcmp(address + 1, "notify") == 0) {
        handle_notify<realtime>(message, endpoint);
        return;
    }

    if (strcmp(address + 1, "dumpOSC") == 0) {
        handle_dumpOSC(message);
        return;
    }

    if (strcmp(address + 1, "clearSched") == 0) {
        handle_clearSched();
        return;
    }

    if (strcmp(address + 1, "error") == 0) {
        handle_error(message);
        return;
    }

    if (strcmp(address + 1, "cmd") == 0) {
        handle_cmd(message, msg_size, endpoint);
        return;
    }

    if (strcmp(address + 1, "version") == 0) {
        handle_version<realtime>(endpoint);
        return;
    }

    if (strcmp(address + 1, "rtMemoryStatus") == 0) {
        handle_rtMemoryStatus<realtime>(endpoint);
        return;
    }

    if (strcmp(address + 1, "none") == 0)
        return;

    handle_unhandled_message(message);
}


template <bool realtime, typename StageFn>
void handle_asynchronous_command(World* world, const char* cmd_name, void* cmd_data, StageFn stage2, StageFn stage3,
                                 StageFn stage4, AsyncFreeFn cleanup, completion_message&& message,
                                 endpoint_ptr&& endpoint) {
    auto call_stage_fn = [](StageFn fn, World* world, void* cmd_data, endpoint_ptr const& endpoint) {
        if constexpr (std::is_same_v<StageFn, AsyncStageFnEx>)
            return !fn || fn(world, cmd_data, endpoint.get());
        else
            return !fn || fn(world, cmd_data);
    };

    // Usually, this API function is called in response to plugin/unit commands (handled *before* DSP computation).
    // We lock the memory pool nevertheless, just in case it's called from RT helper threads.
    // Actually, it's not a good idea to call it from within the perform routine because fire_system_callback()
    // is not thread-safe (the system_interpreter is a SPSC FIFO). On the other hand, calling it in the constructor
    // seems to be safe because constructors are protected by a global lock and therefore never run in parallel.
    spin_lock::scoped_lock lock(system_callback_allocator_lock);

    cmd_dispatcher<realtime>::fire_system_callback([=, message = std::move(message)]() mutable {
        // stage 2 (NRT thread)
        bool result2 = call_stage_fn(stage2, world, cmd_data, endpoint);

        if (!result2) {
            // free in RT thread!
            cmd_dispatcher<realtime>::fire_rt_callback([=, message = std::move(message)]() mutable {
                if (cleanup)
                    (cleanup)(world, cmd_data);
                consume(std::move(message));
            });
            return;
        }

        cmd_dispatcher<realtime>::fire_rt_callback([=, message = std::move(message)]() mutable {
            // stage 3 (RT thread)
            bool result3 = call_stage_fn(stage3, world, cmd_data, endpoint);

            if (!result3) {
                if (cleanup)
                    (cleanup)(world, cmd_data);
                consume(std::move(message));
                return;
            }

            handle_completion_message(std::move(message), endpoint);

            cmd_dispatcher<realtime>::fire_io_callback([=] {
                // stage 4 (NRT thread)
                bool result4 = call_stage_fn(stage4, world, cmd_data, endpoint);

                if (result4 && cmd_name)
                    send_done_message(endpoint, cmd_name);

                // free in RT thread!
                cmd_dispatcher<realtime>::fire_rt_callback([=] {
                    if (cleanup)
                        (cleanup)(world, cmd_data);
                });
            });
        });
    });
}

template <typename StageFn>
void sc_osc_handler::do_asynchronous_command(World* world, void* replyAddr, const char* cmdName, void* cmdData,
                                             StageFn stage2, StageFn stage3, StageFn stage4, AsyncFreeFn cleanup,
                                             int completionMsgSize, const void* completionMsgData) const {
    completion_message msg(completionMsgSize, completionMsgData);

    nova_endpoint* endpoint = static_cast<nova_endpoint*>(replyAddr);
    endpoint_ptr endpoint_ptr(endpoint ? endpoint->shared_from_this() : nullptr);

    if (world->mRealTime)
        handle_asynchronous_command<true>(world, cmdName, cmdData, stage2, stage3, stage4, cleanup, std::move(msg),
                                          std::move(endpoint_ptr));
    else
        handle_asynchronous_command<false>(world, cmdName, cmdData, stage2, stage3, stage4, cleanup, std::move(msg),
                                           std::move(endpoint_ptr));
}

// explicit template instantiations for AsyncStageFn and AsyncStageFnEx
template void sc_osc_handler::do_asynchronous_command<AsyncStageFn>(World*, void*, const char*, void*, AsyncStageFn,
                                                                    AsyncStageFn, AsyncStageFn, AsyncFreeFn, int,
                                                                    const void*) const;

template void sc_osc_handler::do_asynchronous_command<AsyncStageFnEx>(World*, void*, const char*, void*, AsyncStageFnEx,
                                                                      AsyncStageFnEx, AsyncStageFnEx, AsyncFreeFn, int,
                                                                      const void*) const;

template <bool realtime>
void handle_async_unit_command(Unit* unit, const char* cmd_name, void* cmd_data, AsyncUnitStageFn stage2,
                               AsyncUnitStageFn stage3, AsyncUnitStageFn stage4, AsyncFreeFn cleanup,
                               completion_message&& message, endpoint_ptr&& endpoint) {
    // See comment in handle_asynchronous_command().
    spin_lock::scoped_lock lock(system_callback_allocator_lock);

    // Get the owning synth
    sc_synth* synth = static_cast<sc_synth*>(instance->find_synth(unit->mParent->mNode.mID));
    assert(synth != nullptr);
    // If the synth has no parent, it means that it has been removed. This can only happen
    // if DoAsyncUnitCommand() is called in a Unit destructor (which is not allowed).
    // This check is important because it makes sure that we don't increment the reference count
    // that has already gone to zero!
    if (synth->get_parent() == nullptr)
        throw std::runtime_error("cannot call DoAsyncUnitCommand() in a Unit destructor!");

    // make sure that the owning synth is kept alive for the whole duration of the command!
    // This also means we can safely use the synth pointer inside the callbacks.
    synth->add_ref();

    cmd_dispatcher<realtime>::fire_system_callback([=, message = std::move(message)]() mutable {
        // stage 2 (NRT thread)
        bool result2 = !stage2 || stage2(unit, cmd_data, endpoint.get());

        if (!result2) {
            // free in RT thread!
            cmd_dispatcher<realtime>::fire_rt_callback([=, message = std::move(message)]() mutable {
                if (cleanup)
                    (cleanup)(unit->mWorld, cmd_data);
                consume(std::move(message));
                synth->release();
            });
            return;
        }

        cmd_dispatcher<realtime>::fire_rt_callback([=, message = std::move(message)]() mutable {
            // stage 3 (RT thread)
            // Check whether the owning synth has been removed in the meantime. If yes, we pass
            // nullptr as the Unit pointer so that the stage function can detect and properly
            // handle the situation. For example, it may still have to release resources on stage4.
            // If the node can't be found, it has been removed.
            bool alive = synth->get_parent() != nullptr;
            bool result3 = !stage3 || stage3(alive ? unit : nullptr, cmd_data, endpoint.get());

            if (!result3) {
                if (cleanup)
                    (cleanup)(unit->mWorld, cmd_data);
                consume(std::move(message));
                synth->release();
                return;
            }

            // only perform completion message if the synth is still alive!
            if (alive)
                handle_completion_message(std::move(message), endpoint);
            else
                consume(std::move(message));

            cmd_dispatcher<realtime>::fire_io_callback([=] {
                // stage 4 (NRT thread)
                bool result4 = !stage4 || stage4(unit, cmd_data, endpoint.get());

                // only send /done message if the synth has been alive in stage3.
                if (result4 && alive && cmd_name)
                    send_done_message(endpoint, cmd_name);

                // free in RT thread!
                cmd_dispatcher<realtime>::fire_rt_callback([=] {
                    if (cleanup)
                        (cleanup)(unit->mWorld, cmd_data);
                    synth->release();
                });
            });
        });
    });
}

void sc_osc_handler::do_async_unit_command(Unit* unit, void* replyAddr, const char* cmdName, void* cmdData,
                                           AsyncUnitStageFn stage2, AsyncUnitStageFn stage3, AsyncUnitStageFn stage4,
                                           AsyncFreeFn cleanup, int completionMsgSize,
                                           const void* completionMsgData) const {
    completion_message msg(completionMsgSize, completionMsgData);

    nova_endpoint* endpoint = static_cast<nova_endpoint*>(replyAddr);
    endpoint_ptr endpoint_ptr(endpoint ? endpoint->shared_from_this() : nullptr);

    if (unit->mWorld->mRealTime)
        handle_async_unit_command<true>(unit, cmdName, cmdData, stage2, stage3, stage4, cleanup, std::move(msg),
                                        std::move(endpoint_ptr));
    else
        handle_async_unit_command<false>(unit, cmdName, cmdData, stage2, stage3, stage4, cleanup, std::move(msg),
                                         std::move(endpoint_ptr));
}

// called from RT thread, perform in NRT thread, free in RT thread
template <bool realtime> void handle_message_from_RT(FifoMsg& msg) {
    // see handle_asynchronous_command()
    spin_lock::scoped_lock lock(system_callback_allocator_lock);

    cmd_dispatcher<realtime>::fire_system_callback([msg]() mutable {
        msg.Perform();

        cmd_dispatcher<realtime>::fire_rt_callback([msg]() mutable { msg.Free(); });
    });
}

void sc_osc_handler::send_message_from_RT(const World* world, FifoMsg& msg) const {
    if (world->mRealTime)
        handle_message_from_RT<true>(msg);
    else
        handle_message_from_RT<false>(msg);
}

// called from NRT thread, perform in RT thread, free in NRT thread
template <bool realtime> void handle_message_to_RT(FifoMsg& msg) {
    cmd_dispatcher<realtime>::fire_rt_callback([msg]() mutable {
        msg.Perform();

        cmd_dispatcher<realtime>::fire_system_callback([msg]() mutable { msg.Free(); });
    });
}

void sc_osc_handler::send_message_to_RT(const World* world, FifoMsg& msg) const {
    if (world->mRealTime)
        handle_message_to_RT<true>(msg);
    else
        handle_message_to_RT<false>(msg);
}

} /* namespace detail */
} /* namespace nova */

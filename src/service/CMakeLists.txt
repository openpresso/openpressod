target_sources(openpressod_objects PRIVATE
    service_manager.hpp
    service_manager.cpp
    openppressod_service_impl.hpp
    openppressod_service_impl.cpp
    streaming_reactor.hpp
    metrics_stream_reactor.hpp
    metrics_stream_reactor.cpp
    protobuf_helpers.hpp
    protobuf_helpers.cpp
    events_stream_reactor.hpp
    events_stream_reactor.cpp
    brew_history_stream_reactor.hpp
    brew_history_stream_reactor.cpp
)

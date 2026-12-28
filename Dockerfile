FROM gcc:13-bookworm AS build
WORKDIR /src
COPY main.cpp board.hpp book.hpp search.hpp Makefile ./
RUN make CXXFLAGS='-O3 -std=c++17 -Wall -Wextra -Wpedantic -static-libstdc++ -static-libgcc'

FROM debian:bookworm-slim
COPY --from=build /src/freebuff-knight /usr/local/bin/freebuff-knight
USER 65534:65534
CMD ["/usr/local/bin/freebuff-knight"]

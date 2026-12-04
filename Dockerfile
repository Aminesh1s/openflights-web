# Dockerfile - builds and runs the OpenFlights C++ web server on Linux.
# Works on Render, Railway, Fly.io, Google Cloud Run, etc. The host's $PORT is honoured.

FROM debian:bookworm-slim AS build
RUN apt-get update && apt-get install -y --no-install-recommends g++ make && rm -rf /var/lib/apt/lists/*
WORKDIR /app
COPY Makefile .
COPY src ./src
RUN make

FROM debian:bookworm-slim
WORKDIR /app
COPY --from=build /app/openflights ./openflights
COPY src ./src
COPY public ./public
COPY data ./data
COPY student.txt ./student.txt
ENV PORT=8080
EXPOSE 8080
CMD ["./openflights"]

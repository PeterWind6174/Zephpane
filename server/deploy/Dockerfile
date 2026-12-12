FROM scratch
COPY --chmod=0555 zephpane-server /zephpane-server
USER 10001:10001
ENTRYPOINT ["/zephpane-server"]
CMD ["serve"]

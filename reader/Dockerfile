FROM python:3.12-alpine
RUN pip install --no-cache-dir pyserial==3.5 paho-mqtt==2.1.0
COPY espsdr_noise.py /app/espsdr_noise.py
USER root
ENTRYPOINT ["python3", "-u", "/app/espsdr_noise.py"]

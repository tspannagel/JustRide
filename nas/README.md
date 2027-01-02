# JustRide on a NAS

Look at your stats and edit plans and workouts while the head unit is switched off.
The NAS keeps a copy of the head unit's rides, riders, workouts and plans, serves the
same web app, and hands your plan and workout changes to the head unit the next time it
is on (it checks about every minute).

What stays on the head unit:

- **Rides** are only recorded there; the NAS copies them.
- **Riders** (FTP, weight, Max ERG): changes go straight to the head unit and are refused
  while it is off.
- **Firmware and web-app updates** need the tap on the head unit, so they are done from the
  head unit's own page (`http://trainer.local/stats/#device`), not from the NAS.

If a plan was changed on both sides, the NAS copy wins and the head unit's copy is kept in
`data/conflicts/`.

Files that disappear from the head unit (a ride with a corrected date, a past plan workout, but also
another SD card) leave the mirror too. The NAS keeps them for 30 days in `data/trash/<date>/`.

## Setup

1. **Give the head unit a fixed address.** In your router, add a DHCP reservation for the
   head unit (its address is on the device's Wi-Fi screen). Example: `192.168.1.50`.
2. **Copy this folder to the NAS**, e.g. `/volume1/docker/justride/`.
3. **The web app is built into the image** (the release's www zip, downloaded while the image
   is built; `docker compose up -d --build` uses the newest version in the Dockerfile, pass
   another with `--build-arg JR_VERSION=<version>`). Use the same version as on the head unit.
   `nas_build_image.sh` builds it on a computer for the newest git tag and pushes it to a
   registry on the NAS, as `latest` and as the version (e.g. `1.0.0-beta.4`, to go back to). To serve your own copy instead, put it in `./www/stats/` (the
   `./www` mount wins when it has an `index.html` or `index.html.gz`).

4. **Set the address** in `compose.yaml` (`JR_DEVICE`). If you open the NAS by a name
   (e.g. `nas.local`) rather than its IP address, add that name to `JR_HOSTS`.
5. **Start it:**

   ```sh
   docker compose up -d --build
   ```

   The container gives `./data` to user 1000 (`JR_UID`/`JR_GID`) at start and then runs as
   that user, so it doesn't matter who created the folder.

6. Open `http://<nas-address>:8080/`. With the head unit off, a bar at the top says so
   and how old the data is.

On Synology/QNAP you can do steps 5 and 6 in Container Manager / Container Station with
"Create project" and this `compose.yaml`.

With Podman instead of Docker, build with `podman build --format docker -t justride-nas nas/`
(otherwise the health check in the Dockerfile is dropped) and run it with the same port and
volumes as in `compose.yaml`.

## "The NAS can't reach the head unit"
The bar shows the address the NAS tried and why it failed.
- **The address differs from the one on the head unit's Wi-Fi screen:** the router gave it another one.
  Correct `JR_DEVICE`, run `docker compose up -d` and set the DHCP reservation (step 1).
- **`trainer.local` and "Name ..."/"Try again":** Docker's default network can't look up that name. Use the IP address.
- **The address is right, `timed out`:** open `http://<that address>/stats/` in a browser. If that works, send
  the output of `docker logs justride`.
- During a ride the head unit's Wi-Fi is off; that is normal.

"Head unit is on, but copying its data fails" appears only after 5 minutes without a complete sync;
it names the file or request.

## Updating

- Rebuild the image for the new release (`nas_build_image.sh`, then `docker compose pull &&
  docker compose up -d` on the NAS). The head unit gets its web app separately
  (`tools/web_deploy.sh` or the Device page on the head unit).

## Safety and access

- Keep it on your home network. Don't forward the port on your router; use your NAS's or
  router's VPN to reach it from outside. HTTPS is optional through the NAS's reverse proxy.
- The NAS talks to the head unit like the web app does and can't do anything the web app
  couldn't: firmware and web-app uploads are passed straight on to the head unit while it is on,
  which still refuses them unless someone tapped *Allow firmware update* on it; no adding or
  deleting riders while the head unit is off (switching the active rider and editing FTP, weight
  and limits are queued like plans).

## Without Docker

From the repo, nothing to set:

```sh
python3 nas/justride_nas.py          # then open http://localhost:8080/
```

It finds the head unit as `trainer.local`, serves the web app from `www/stats/` and keeps its data in
`nas/data/`. The first sync copies every ride and takes a few minutes; the head unit answers slowly
meanwhile. Options: `--device 192.168.1.50`, `--www`, `--data`, `--port`.

Tests: `python3 -m unittest discover -s test/tools`.

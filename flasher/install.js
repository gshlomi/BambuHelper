// The only code with serial access is the version-pinned, same-origin ESP Web Tools component.
const confirmation = document.getElementById("confirm-device");
const button = document.getElementById("install-button");
const status = document.getElementById("install-status");

let ready = false;
function update() {
  button.disabled = !ready || !confirmation.checked;
  if (ready) {
    status.textContent = confirmation.checked
      ? "Ready. Select the panel’s serial port to continue."
      : "Confirm your panel to enable installation.";
  }
}
confirmation.addEventListener("change", update);
update();

async function initialize() {
  if (!window.isSecureContext || !("serial" in navigator)) {
    status.textContent = "Browser flashing requires HTTPS and desktop Chrome or Edge. You can still download the firmware below.";
    confirmation.disabled = true;
    return;
  }
  try {
    await import("./vendor/esp-web-tools/install-button.js");
    await customElements.whenDefined("esp-web-install-button");
    ready = true;
    update();
  } catch (error) {
    console.error("Could not load ESP Web Tools", error);
    status.textContent = "The installer could not load. Reload this page or use the manual firmware downloads.";
  }
}
initialize();

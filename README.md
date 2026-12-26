# Triggers

A [tinkerglass](https://tinkerglass.org) mod for DJI Goggles 3 that changes the settings of other mods by itself.
Example: with Quality of Life installed, hide DJI's OSD only while a drone is connected.

It can also turn mods on and off together, and control them with your radio.

> **Using the controller? Turn StickTime off.** ELRS Joy serves only one mod at a time, so while StickTime (or ELRS Sticks) is open, controller triggers do not work.

## Making a rule

Open **Triggers → Edit rules** in the tinkerglass menu, or the mod's panel in the web app:

1. **When**: add one or more triggers. With more than one, choose *all (AND)* or *any (OR)*. Each trigger can be turned round (*connected* / *not connected*).
2. **Then set**: pick a mod, one of its settings, its value while the rule applies, and its value otherwise (or *leave as it is*). A mod's own switch and its buttons (for example *Recenter head tracking*) are in the same list.
3. **Applies**: *while met*, or *on / off each time*, so that a momentary switch works as a button.

| Trigger | |
| --- | --- |
| Drone | connected / not connected |
| Drone motors | armed / not armed |
| Connected drone | is / is not a chosen model |
| Goggles recording, Drone recording | on / off |
| Real View | open / closed |
| Analog mode | on / off |
| Goggles battery | below / not below 10 to 90 % |
| Controller | channel 1 to 16 is / is not low, middle or high |
| Controller link | connected / not connected |
| Another mod | its switch or a setting has / has not a chosen value (a number: at least / below) |
| Flight controller OSD | shows / does not show a text: ANGL, ACRO, RTH, LOW BATTERY and others (any text in the web panel) |
| Flight time | over 1 to 20 minutes since arming |
| Goggles charging | on / off |
| Goggles temperature | over 50 to 90 °C |

If two rules change the same setting, the first one that applies wins. To mix AND and OR, make several rules.

## The controller

1. Install [ELRS Joy](https://github.com/guerradr/tinkerglass-mod-elrs_joy) and turn it on. Connect an ELRS transmitter to it as its page says (it uses the module's Wi-Fi joystick mode).
2. **Turn StickTime off** and close ELRS Sticks. If one of them is open, Triggers says so on its page and in the panel, and your rules stay as they are.
3. In a rule, choose *Controller*, a channel and a position.

ELRS Joy is what reads the radio. If it cannot reach the module while you fly, neither can Triggers.

## Good to know

- A rule that would change its own trigger, directly or through another rule, does nothing and says so.
- An action runs once each time the triggers come to be met, not when the goggles start with them met.
- Only settings that apply live are offered. Text settings and settings that need a restart of the UI are not.
- A trigger counts as gone after 3 seconds, so a short link loss changes nothing. *Wait before switching back* changes that (0 to 30 s). The controller and other mods count at once, OSD texts after a second at most.
- A setting you change by hand stays until the rule next starts or stops applying.
- A trigger whose state cannot be read counts as neither true nor false.
- Turn *Triggers on* off before you uninstall the mod, so settings that a rule holds go back first.

## Development

With a [tinkerglass](https://github.com/tinkerglass-org/tinkerglass) checkout next to this one, from that checkout:

```sh
pnpm exec tsx --test ../tinkerglass-mod-triggers/test/triggers.test.ts
pnpm tg dev check --dir=../tinkerglass-mod-triggers --target=g3
pnpm tg dev panel --dir=../tinkerglass-mod-triggers
pnpm tg dev pack --dir=../tinkerglass-mod-triggers --panel=out/panels/triggers
```

The format of the rules file is described in `rules.h`.

## License

AGPL-3.0-or-later

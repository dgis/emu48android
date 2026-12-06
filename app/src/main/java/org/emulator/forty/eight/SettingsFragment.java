// This program is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation; either version 2 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License along
// with this program; if not, write to the Free Software Foundation, Inc.,
// 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.

package org.emulator.forty.eight;

import android.app.Activity;
import android.app.Dialog;
import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.content.res.Configuration;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.os.Build;
import android.os.Bundle;
import android.os.Vibrator;
import android.os.VibratorManager;
import android.text.InputType;
import android.util.Log;
import android.view.LayoutInflater;
import android.view.Menu;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.widget.ArrayAdapter;
import android.widget.EditText;
import android.widget.Spinner;

import androidx.activity.result.ActivityResultLauncher;
import androidx.activity.result.contract.ActivityResultContracts;
import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import androidx.appcompat.app.AlertDialog;
import androidx.appcompat.app.AppCompatDialog;
import androidx.appcompat.app.AppCompatDialogFragment;
import androidx.appcompat.widget.Toolbar;
import androidx.preference.Preference;
import androidx.preference.PreferenceFragmentCompat;
import androidx.preference.SeekBarPreference;

import org.emulator.calculator.EmuApplication;
import org.emulator.calculator.NativeLib;
import org.emulator.calculator.Settings;
import org.emulator.calculator.Utils;
import org.emulator.calculator.usbserial.DevicesDialogFragment;
import org.emulator.calculator.usbserial.DevicesFragment;

import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.util.Arrays;
import java.util.HashSet;
import java.util.Locale;

public class SettingsFragment extends AppCompatDialogFragment {

	private static final String TAG = "SettingsFragment";
	protected final boolean debug = false;

	private static Settings settings;
	private final HashSet<String> settingsKeyChanged = new HashSet<>();
	private final Settings.OnOneKeyChangedListener sharedPreferenceChangeListener = settingsKeyChanged::add;
	private GeneralPreferenceFragment generalPreferenceFragment;

	public interface OnSettingsKeyChangedListener {
		void onSettingsKeyChanged(HashSet<String> settingsKeyChanged);
	}

	private OnSettingsKeyChangedListener onSettingsKeyChangedListener;

	@Override
	public void onCreate(Bundle savedInstanceState) {
		super.onCreate(savedInstanceState);

		settings = EmuApplication.getSettings();
		settings.registerOnOneKeyChangeListener(sharedPreferenceChangeListener);

		setStyle(AppCompatDialogFragment.STYLE_NO_FRAME, R.style.AppTheme);
	}

	@NonNull
	@Override
	public Dialog onCreateDialog(Bundle savedInstanceState) {
		Dialog dialog = new AppCompatDialog(requireContext(), getTheme()) {
			@Override
			public void onBackPressed() {
				super.onBackPressed();
				dialogResult();
				dismiss();
			}
		};
		dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
		return dialog;
	}

	@Override
	public View onCreateView(@NonNull LayoutInflater inflater, ViewGroup container, Bundle savedInstanceState) {

		String title = getString(settings.getIsDefaultSettings() ? R.string.dialog_common_settings_title : R.string.dialog_state_settings_title);
		Dialog dialog = getDialog();
		if(dialog != null)
			dialog.setTitle(title);

		View view = inflater.inflate(R.layout.fragment_settings, container, false);

		// Configure the toolbar

		Toolbar toolbar = view.findViewById(R.id.my_toolbar);
		toolbar.setTitle(title);
		Utils.colorizeDrawableWithColor(requireContext(), toolbar.getNavigationIcon(), android.R.attr.colorForeground);
		toolbar.setNavigationOnClickListener(v -> {
			dialogResult();
			dismiss();
		});
		toolbar.inflateMenu(R.menu.fragment_settings);
		Menu menu = toolbar.getMenu();
		menu.findItem(R.id.menu_settings_reset_to_default).setEnabled(settings.getIsDefaultSettings());
		menu.findItem(R.id.menu_settings_reset_to_common).setEnabled(!settings.getIsDefaultSettings());
		toolbar.setOnMenuItemClickListener(item -> {
			int id = item.getItemId();
			if(id == R.id.menu_settings_reset_to_default) {
				settings.clearCommonDefaultSettings();
				restartPreferenceFragment();
			} else if(id == R.id.menu_settings_reset_to_common) {
				settings.clearEmbeddedStateSettings();
				restartPreferenceFragment();
			}
			return true;
		});

		// Insert the Preference fragment
		restartPreferenceFragment();
		return view;
	}

	/**
	 * Start or restart the preference fragment to take into account the new settings.
	 */
	private void restartPreferenceFragment() {
		if(generalPreferenceFragment != null)
			getChildFragmentManager().beginTransaction().remove(generalPreferenceFragment).commit();
		generalPreferenceFragment = new GeneralPreferenceFragment();
		getChildFragmentManager().beginTransaction().replace(R.id.settingsContent, generalPreferenceFragment).commit();
	}

	/**
	 * Common method to handle the result of the dialog.
	 */
	private void dialogResult() {
		if (onSettingsKeyChangedListener != null)
			onSettingsKeyChangedListener.onSettingsKeyChanged(settingsKeyChanged);
	}

	@Override
	public void onDestroy() {
		settings.unregisterOnOneKeyChangeListener();
		super.onDestroy();
	}

	void registerOnSettingsKeyChangedListener(OnSettingsKeyChangedListener listener) {
		if(debug) Log.d(TAG, "registerOnSettingsKeyChangedListener()");
		onSettingsKeyChangedListener = listener;
	}

	void unregisterOnSettingsKeyChangedListener() {
		if(debug) Log.d(TAG, "unregisterOnSettingsKeyChangedListener()");
		onSettingsKeyChangedListener = null;
	}

	public static class GeneralPreferenceFragment extends PreferenceFragmentCompat {

		Preference preferencePort2load = null;
		Preference preferenceSdCard = null;

		private ActivityResultLauncher<Intent> sdCardImageLauncher = null;
		private ActivityResultLauncher<Intent> sdCardCreateLauncher = null;
		private int createSdCardSizeMB = 16;

		private ActivityResultLauncher<Intent> port2FileLauncher = null;
		private ActivityResultLauncher<Intent> port2CreateLauncher = null;
		private int createRamCardSizeKB = 32;

		@Override
		public void onCreate(@Nullable Bundle savedInstanceState) {
			// They must be registered before onStart() to pick or to make an SD card image with the document picker.
			sdCardImageLauncher = registerForActivityResult(new ActivityResultContracts.StartActivityForResult(), result -> {
				if(result.getResultCode() == Activity.RESULT_OK && result.getData() != null) {
					Uri uri = result.getData().getData();
					if(uri != null) {
						String url = uri.toString();
						settings.putString("settings_sdcard", url);
						Utils.makeUriPersistable(requireContext(), result.getData(), uri);
						updateSdCardFilename(url);
					}
				}
			});
			sdCardCreateLauncher = registerForActivityResult(new ActivityResultContracts.StartActivityForResult(), result -> {
				if(result.getResultCode() == Activity.RESULT_OK && result.getData() != null) {
					Uri uri = result.getData().getData();
					if(uri != null) {
						String url = uri.toString();
						// Keep the access to the new file, then fill it with a new FAT16 volume of the chosen size.
						Utils.makeUriPersistable(requireContext(), result.getData(), uri);
						if(NativeLib.createSdCardImage(url, createSdCardSizeMB)) {
							settings.putString("settings_sdcard", url);
							updateSdCardFilename(url);
						} else
							Utils.showAlert(requireContext(), getString(R.string.settings_sdcard_create_failed));
					}
				}
			});
			port2FileLauncher = registerForActivityResult(new ActivityResultContracts.StartActivityForResult(), result -> {
				if(result.getResultCode() == Activity.RESULT_OK && result.getData() != null) {
					Uri uri = result.getData().getData();
					if(uri != null) {
						String url = uri.toString();
						settings.putString("settings_port2load", url);
						Utils.makeUriPersistable(requireContext(), result.getData(), uri);
						updatePort2LoadFilename(url);
					}
				}
			});
			port2CreateLauncher = registerForActivityResult(new ActivityResultContracts.StartActivityForResult(), result -> {
				if(result.getResultCode() == Activity.RESULT_OK && result.getData() != null) {
					Uri uri = result.getData().getData();
					if(uri != null) {
						String url = uri.toString();
						// Keep the access to the new file, then fill it with zeros of the chosen size.
						Utils.makeUriPersistable(requireContext(), result.getData(), uri);
						if(makeRamCardFile(url, createRamCardSizeKB)) {
							settings.putString("settings_port2load", url);
							updatePort2LoadFilename(url);
						} else
							Utils.showAlert(requireContext(), getString(R.string.settings_port2load_create_failed));
					}
				}
			});
			super.onCreate(savedInstanceState);
		}

		@Override
		public void onCreatePreferences(Bundle savedInstanceState, String rootKey) {

			// Register our own settings data store
			getPreferenceManager().setPreferenceDataStore(EmuApplication.getSettings());

			// Load the preferences from an XML resource
			setPreferencesFromResource(R.xml.pref_general, rootKey);


			// Sound settings

			SeekBarPreference preferenceSoundVolume = findPreference("settings_sound_volume");
			if(preferenceSoundVolume != null) {
				if(!NativeLib.getSoundEnabled()) {
					preferenceSoundVolume.setSummary("Cannot initialize the sound engine.");
					preferenceSoundVolume.setEnabled(false);
				} else {
					preferenceSoundVolume.setOnPreferenceClickListener(preference -> {
						AlertDialog.Builder alert = new AlertDialog.Builder(requireContext());
						alert.setTitle(R.string.settings_sound_volume_dialog_title);
						final EditText input = new EditText(getContext());
						input.setInputType(InputType.TYPE_CLASS_NUMBER);
						input.setRawInputType(Configuration.KEYBOARD_12KEY);
						input.setFocusable(true);
						input.setText(String.format(Locale.US,"%d", preferenceSoundVolume.getValue()));
						alert.setView(input);
						alert.setPositiveButton(R.string.message_ok, (dialog, whichButton) -> {
							String newValueText = input.getText().toString();
							try {
								int newValue = Integer.parseInt(newValueText);
								if(newValue >= preferenceSoundVolume.getMin() && newValue <= preferenceSoundVolume.getMax())
									preferenceSoundVolume.setValue(newValue);
							} catch (NumberFormatException ignored) {}
						});
						alert.setNegativeButton(R.string.message_cancel, (dialog, whichButton) -> {});
						alert.show();
						return true;
					});
				}
			}

			// Haptic feedback settings

			Vibrator vibrator;
			if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
				vibrator = ((VibratorManager)requireContext().getSystemService(Context.VIBRATOR_MANAGER_SERVICE)).getDefaultVibrator();
			} else {
				vibrator = (Vibrator) requireContext().getSystemService(Context.VIBRATOR_SERVICE);
			}

			SeekBarPreference preferenceHapticFeedbackDuration = findPreference("settings_haptic_feedback_duration");
			if(preferenceHapticFeedbackDuration != null) {
				preferenceHapticFeedbackDuration.setOnPreferenceChangeListener((preference, newValue) -> {
					if(newValue instanceof Integer)
						Utils.vibrate(vibrator, (int)newValue);
					return true;
				});
				preferenceHapticFeedbackDuration.setOnPreferenceClickListener(preference -> {
					AlertDialog.Builder alert = new AlertDialog.Builder(requireContext());
					alert.setTitle(R.string.settings_haptic_feedback_dialog_title);
					final EditText input = new EditText(getContext());
					input.setInputType(InputType.TYPE_CLASS_NUMBER);
					input.setRawInputType(Configuration.KEYBOARD_12KEY);
					input.setFocusable(true);
					input.setText(String.format(Locale.US,"%d", preferenceHapticFeedbackDuration.getValue()));
					alert.setView(input);
					alert.setPositiveButton(R.string.message_ok, (dialog, whichButton) -> {
						String newValueText = input.getText().toString();
						try {
							int newValue = Integer.parseInt(newValueText);
							if(newValue >= preferenceHapticFeedbackDuration.getMin() && newValue <= preferenceHapticFeedbackDuration.getMax()) {
								preferenceHapticFeedbackDuration.setValue(newValue);
								Utils.vibrate(vibrator, newValue);
							}
						} catch (NumberFormatException ignored) {}
					});
					alert.setNegativeButton(R.string.message_cancel, (dialog, whichButton) -> {});
					alert.show();
					return true;
				});
			}

			// Background color settings

			Preference preferenceBackgroundFallbackColor = findPreference("settings_background_fallback_color");
//            final ColorPickerPreferenceCompat preferenceBackgroundCustomColor = (ColorPickerPreferenceCompat)findPreference("settings_background_custom_color");
			if(preferenceBackgroundFallbackColor != null /*&& preferenceBackgroundCustomColor != null*/) {
				final String[] stringArrayBackgroundFallbackColor = getResources().getStringArray(R.array.settings_background_fallback_color_item);
				Preference.OnPreferenceChangeListener onPreferenceChangeListenerBackgroundFallbackColor = (preference, value) -> {
					if(value != null) {
						String stringValue = value.toString();
						int backgroundFallbackColor = -1;
						try {
							backgroundFallbackColor = Integer.parseInt(stringValue);
						} catch (NumberFormatException ignored) {}
						if(backgroundFallbackColor >= 0 && backgroundFallbackColor < stringArrayBackgroundFallbackColor.length)
							preference.setSummary(stringArrayBackgroundFallbackColor[backgroundFallbackColor]);
//                            preferenceBackgroundCustomColor.setEnabled(backgroundFallbackColor == 2);
					}
					return true;
				};
				preferenceBackgroundFallbackColor.setOnPreferenceChangeListener(onPreferenceChangeListenerBackgroundFallbackColor);
				onPreferenceChangeListenerBackgroundFallbackColor.onPreferenceChange(preferenceBackgroundFallbackColor,
						settings.getString(preferenceBackgroundFallbackColor.getKey(), "0"));


				//preferenceBackgroundCustomColor.setColorValue(customColor);

//                Preference.OnPreferenceChangeListener onPreferenceChangeListenerBackgroundCustomColor = new Preference.OnPreferenceChangeListener() {
//                    @Override
//                    public boolean onPreferenceChange(Preference preference, Object value) {
//                        if(value != null) {
//                            int customColor = (Integer)value;
//                        }
//                        return true;
//                    }
//                };
//                preferenceBackgroundCustomColor.setOnPreferenceChangeListener(onPreferenceChangeListenerBackgroundCustomColor);
//                onPreferenceChangeListenerBackgroundCustomColor.onPreferenceChange(preferenceBackgroundCustomColor, sharedPreferences.getBoolean(preferenceBackgroundCustomColor.getKey(), false));
			}

			// Macro

			Preference preferenceMacroRealSpeed = findPreference("settings_macro_real_speed");
			Preference preferenceMacroManualSpeed = findPreference("settings_macro_manual_speed");
			if(preferenceMacroRealSpeed != null && preferenceMacroManualSpeed != null) {
				Preference.OnPreferenceChangeListener onPreferenceChangeListenerMacroRealSpeed = (preference, value) -> {
					if(value != null)
						preferenceMacroManualSpeed.setEnabled(!(Boolean) value);
					return true;
				};
				preferenceMacroRealSpeed.setOnPreferenceChangeListener(onPreferenceChangeListenerMacroRealSpeed);
				onPreferenceChangeListenerMacroRealSpeed.onPreferenceChange(preferenceMacroRealSpeed, settings.getBoolean(preferenceMacroRealSpeed.getKey(), true));
			}

			// Ports 1 & 2 settings

			Preference preferencePort1en = findPreference("settings_port1en");
			Preference preferencePort1wr = findPreference("settings_port1wr");
			Preference preferencePort2en = findPreference("settings_port2en");
			Preference preferencePort2wr = findPreference("settings_port2wr");
			preferencePort2load = findPreference("settings_port2load");
			if(preferencePort1en != null && preferencePort1wr != null
					&& preferencePort2en != null && preferencePort2wr != null
					&& preferencePort2load != null) {
				boolean enablePortPreferences = NativeLib.isPortExtensionPossible();

				Preference.OnPreferenceChangeListener onPreferenceChangeListenerPort1en = (preference, value) -> {
					preferencePort1en.setEnabled(enablePortPreferences);
					preferencePort1wr.setEnabled(enablePortPreferences);
					return true;
				};
				preferencePort1en.setOnPreferenceChangeListener(onPreferenceChangeListenerPort1en);
				onPreferenceChangeListenerPort1en.onPreferenceChange(preferencePort1en, settings.getBoolean(preferencePort1en.getKey(), false));

				Preference.OnPreferenceChangeListener onPreferenceChangeListenerPort2en = (preference, value) -> {
					preferencePort2en.setEnabled(enablePortPreferences);
					preferencePort2wr.setEnabled(enablePortPreferences);
					preferencePort2load.setEnabled(enablePortPreferences);
					return true;
				};
				preferencePort2en.setOnPreferenceChangeListener(onPreferenceChangeListenerPort2en);
				onPreferenceChangeListenerPort2en.onPreferenceChange(preferencePort2en, settings.getBoolean(preferencePort2en.getKey(), false));

				updatePort2LoadFilename(settings.getString(preferencePort2load.getKey(), ""));
				preferencePort2load.setOnPreferenceClickListener(preference -> {
					AlertDialog.Builder dialogBuilder = new AlertDialog.Builder(requireContext());
					View dialogView = LayoutInflater.from(requireContext()).inflate(R.layout.alert_port2_file, null);
					dialogBuilder.setTitle(R.string.settings_port2load_title);
					dialogBuilder.setView(dialogView);
					dialogBuilder.setNegativeButton(R.string.message_cancel, (dialog, which) -> {});
					AlertDialog alertDialog = dialogBuilder.create();

					dialogView.findViewById(R.id.textViewPort2Choose).setOnClickListener(v -> {
						// Use a file which already exists.
						alertDialog.dismiss();
						Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
						intent.addCategory(Intent.CATEGORY_OPENABLE);
						intent.setType("*/*");
						intent.putExtra(Intent.EXTRA_TITLE, "shared.bin");
						port2FileLauncher.launch(intent);
					});

					dialogView.findViewById(R.id.textViewPort2None).setOnClickListener(v -> {
						// No Port 2 file: the port is left without card.
						settings.putString(preferencePort2load.getKey(), "");
						updatePort2LoadFilename("");
						alertDialog.dismiss();
					});

					Spinner spinnerRamCardSize = dialogView.findViewById(R.id.spinnerRamCardSize);
					ArrayAdapter<CharSequence> ramCardSizeAdapter = ArrayAdapter.createFromResource(requireContext(),
							R.array.ram_cards, android.R.layout.simple_spinner_item);
					ramCardSizeAdapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
					spinnerRamCardSize.setAdapter(ramCardSizeAdapter);

					dialogView.findViewById(R.id.buttonRamCardCreate).setOnClickListener(v -> {
						String[] sizeValues = getResources().getStringArray(R.array.ram_cards_value);
						int position = spinnerRamCardSize.getSelectedItemPosition();
						String sizeTitle = "32kb";
						int sizeKB = 32;
						if(position >= 0 && position < sizeValues.length) {
							try {
								sizeKB = Integer.parseInt(sizeValues[position]);
								sizeTitle = sizeKB < 1024 ? sizeKB + "kb" : (sizeKB / 1024) + "mb";
							} catch (NumberFormatException ignored) {
								// Keep the smallest size.
							}
						}
						alertDialog.dismiss();
						createRamCardSizeKB = sizeKB;
						Intent intent = new Intent(Intent.ACTION_CREATE_DOCUMENT);
						intent.addCategory(Intent.CATEGORY_OPENABLE);
						intent.setType("*/*");
						intent.putExtra(Intent.EXTRA_TITLE, "shared-" + sizeTitle + ".bin");
						port2CreateLauncher.launch(intent);
					});

					alertDialog.show();
					return true;
				});
			}


			// Port 2 flash (HP49 / HP50)

			Preference preferenceFlashPort2 = findPreference("settings_flash_port2");
			if(preferenceFlashPort2 != null) {
				int cCurrentRomType = NativeLib.getCurrentModel();
				if(cCurrentRomType == 'X' || cCurrentRomType == 'Q') {
					String flashPort2Filename = settings.getString(preferenceFlashPort2.getKey(), "");
					String displayName = flashPort2Filename;
					try {
						displayName = Utils.getFileName(getActivity(), flashPort2Filename);
					} catch (Exception e) {
						// Do nothing
					}
					preferenceFlashPort2.setSummary(displayName);
					//TODO offer the possibility to manage the Flash from here too.
					preferenceFlashPort2.setOnPreferenceClickListener(preference -> {
						new AlertDialog.Builder(requireContext())
								.setTitle(getString(R.string.settings_flash_port2_title))
								.setMessage(getString(R.string.settings_flash_port2_dialog_description))
								.setPositiveButton(android.R.string.ok, (dialog1, which1) -> {
								}).show();
						return true;
					});
				} else
					preferenceFlashPort2.setEnabled(false);
			}


			// SD card image of the HP49G+/HP50G (Port 3)

			preferenceSdCard = findPreference("settings_sdcard");
			if(preferenceSdCard != null) {
				// Only the HP49G+/HP50G has this port; without a loaded document, the image is chosen as the default one.
				preferenceSdCard.setEnabled(!NativeLib.isDocumentAvailable() || NativeLib.getCurrentModel() == 'Q');
				updateSdCardFilename(settings.getString(preferenceSdCard.getKey(), ""));
				preferenceSdCard.setOnPreferenceClickListener(preference -> {
					AlertDialog.Builder dialogBuilder = new AlertDialog.Builder(requireContext());
					View dialogView = LayoutInflater.from(requireContext()).inflate(R.layout.alert_sdcard_image, null);
					dialogBuilder.setTitle(R.string.settings_sdcard_title);
					dialogBuilder.setView(dialogView);
					dialogBuilder.setNegativeButton(R.string.message_cancel, (dialog, which) -> {});
					AlertDialog alertDialog = dialogBuilder.create();

					dialogView.findViewById(R.id.textViewSdCardChoose).setOnClickListener(v -> {
						// Use an image which already exists.
						alertDialog.dismiss();
						Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
						intent.addCategory(Intent.CATEGORY_OPENABLE);
						intent.setType("*/*");
						intent.putExtra(Intent.EXTRA_TITLE, "sdcard.img");
						sdCardImageLauncher.launch(intent);
					});

					dialogView.findViewById(R.id.textViewSdCardNone).setOnClickListener(v -> {
						// The calculator runs without card.
						settings.putString(preferenceSdCard.getKey(), "");
						updateSdCardFilename("");
						alertDialog.dismiss();
					});

					// The same sizes as the Windows "Memory cards" page: 16 MB to 2 GB.
					Spinner spinnerSdCardSize = dialogView.findViewById(R.id.spinnerSdCardSize);
					ArrayAdapter<CharSequence> sdCardSizeAdapter = ArrayAdapter.createFromResource(requireContext(),
							R.array.settings_sdcard_size_item, android.R.layout.simple_spinner_item);
					sdCardSizeAdapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
					spinnerSdCardSize.setAdapter(sdCardSizeAdapter);

					dialogView.findViewById(R.id.buttonSdCardCreate).setOnClickListener(v -> {
						String[] sizeValues = getResources().getStringArray(R.array.settings_sdcard_size_value);
						int position = spinnerSdCardSize.getSelectedItemPosition();
						int sizeMB = 16;
						if(position >= 0 && position < sizeValues.length) {
							try {
								sizeMB = Integer.parseInt(sizeValues[position]);
							} catch (NumberFormatException ignored) {
								// Keep the smallest size.
							}
						}
						alertDialog.dismiss();
						createSdCardSizeMB = sizeMB;
						Intent intent = new Intent(Intent.ACTION_CREATE_DOCUMENT);
						intent.addCategory(Intent.CATEGORY_OPENABLE);
						intent.setType("*/*");
						intent.putExtra(Intent.EXTRA_TITLE, "sdcard-" + sizeMB + "MB.img");
						sdCardCreateLauncher.launch(intent);
					});

					alertDialog.show();
					return true;
				});
			}


			// Serial ports

			Preference preferenceSerialPortsWire = findPreference("settings_serial_ports_wire");
			if(preferenceSerialPortsWire != null) {
				String serialPortsWire = settings.getString(preferenceSerialPortsWire.getKey(), "");
				serialPortsWire = DevicesFragment.SerialConnectParameters.fromSettingsString(serialPortsWire).toDisplayString(requireContext());
				preferenceSerialPortsWire.setSummary(serialPortsWire);
				preferenceSerialPortsWire.setOnPreferenceClickListener(preference -> {
					DevicesDialogFragment devicesDialogFragment = new DevicesDialogFragment();
					devicesDialogFragment.setOnSerialDeviceClickedListener((serialConnectParameters) -> {
						preferenceSerialPortsWire.setSummary(serialConnectParameters.toDisplayString(requireContext()));
						settings.putString(preferenceSerialPortsWire.getKey(), serialConnectParameters.toSettingsString());
					});
					devicesDialogFragment.show(getChildFragmentManager(), "DevicesDialogFragment");
					return true;
				});
			}

			Preference preferenceSerialPortsIr = findPreference("settings_serial_ports_ir");
			if(preferenceSerialPortsIr != null) {
				String serialPortsIr = settings.getString(preferenceSerialPortsIr.getKey(), "");
				serialPortsIr = DevicesFragment.SerialConnectParameters.fromSettingsString(serialPortsIr).toDisplayString(requireContext());
				preferenceSerialPortsIr.setSummary(serialPortsIr);
				preferenceSerialPortsIr.setOnPreferenceClickListener(preference -> {
					DevicesDialogFragment devicesDialogFragment = new DevicesDialogFragment();
					devicesDialogFragment.setOnSerialDeviceClickedListener((serialConnectParameters) -> {
						preferenceSerialPortsIr.setSummary(serialConnectParameters.toDisplayString(requireContext()));
						settings.putString(preferenceSerialPortsIr.getKey(), serialConnectParameters.toSettingsString());
					});
					devicesDialogFragment.show(getChildFragmentManager(), "DevicesDialogFragment");
					return true;
				});
			}
		}

		void updateSdCardFilename(String sdFilename) {
			if(preferenceSdCard != null) {
				String displayName = getString(R.string.settings_sdcard_none);
				if(sdFilename != null && !sdFilename.isEmpty()) {
					displayName = sdFilename;
					try {
						displayName = Utils.getFileName(getActivity(), sdFilename);
					} catch (Exception e) {
						// Do nothing
					}
				}
				preferenceSdCard.setSummary(displayName);
			}
		}

		/**
		 * Fill the document the system has just made with a RAM card of sizeKB kilobytes:
		 * the same content as the "Create RAM Card" menu item, which is the file MapPort2()
		 * of files.c expects (twice the size, filled with zeros).
		 */
		private boolean makeRamCardFile(String url, int sizeKB) {
			ContentResolver contentResolver = requireContext().getContentResolver();
			try (ParcelFileDescriptor pfd = contentResolver.openFileDescriptor(Uri.parse(url), "w");
				 OutputStream outputStream = pfd != null ? new FileOutputStream(pfd.getFileDescriptor()) : null) {
				if(outputStream == null)
					return false;
				int size = 2 * sizeKB;
				byte[] zero = new byte[1024];
				Arrays.fill(zero, (byte) 0);
				for (int i = 0; i < size; i++)
					outputStream.write(zero);
				outputStream.flush();
				return true;
			} catch (IOException | SecurityException e) {
				Log.w(TAG, "makeRamCardFile() " + e.getMessage());
				return false;
			}
		}

		void updatePort2LoadFilename(String port2Filename) {
			if(preferencePort2load != null) {
				String displayName = getString(R.string.settings_port2load_none);
				if(port2Filename != null && !port2Filename.isEmpty()) {
					displayName = port2Filename;
					try {
						displayName = Utils.getFileName(getActivity(), port2Filename);
					} catch (Exception e) {
						// Do nothing
					}
				}
				preferencePort2load.setSummary(displayName);
			}
		}
	}
}

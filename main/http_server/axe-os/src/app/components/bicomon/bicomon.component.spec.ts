import { CommonModule } from '@angular/common';
import { NO_ERRORS_SCHEMA } from '@angular/core';
import { ComponentFixture, TestBed } from '@angular/core/testing';
import { ReactiveFormsModule } from '@angular/forms';
import { ToastrService } from 'ngx-toastr';
import { firstValueFrom, of } from 'rxjs';
import { BicomonStatus } from 'src/app/generated/models';
import { DiffSuffixPipe } from 'src/app/pipes/diff-suffix.pipe';
import { SystemApiService } from 'src/app/services/system.service';
import { BicomonComponent } from './bicomon.component';

describe('BicomonComponent', () => {
  const status: BicomonStatus = { url: 'https://example.com', keySet: true, bypassSet: false, found: 2, sent: 1, lastStatus: 200 };
  let component: BicomonComponent;
  let fixture: ComponentFixture<BicomonComponent>;
  let systemService: jasmine.SpyObj<SystemApiService>;

  beforeEach(async () => {
    systemService = jasmine.createSpyObj('SystemApiService', ['getBicomonStatus', 'getBicomonShares', 'updateSystem']);
    systemService.getBicomonStatus.and.returnValue(of(status));
    systemService.getBicomonShares.and.returnValue(of([]));
    systemService.updateSystem.and.returnValue(of(undefined));

    await TestBed.configureTestingModule({
      declarations: [BicomonComponent],
      imports: [CommonModule, ReactiveFormsModule, DiffSuffixPipe],
      providers: [
        { provide: SystemApiService, useValue: systemService },
        { provide: ToastrService, useValue: jasmine.createSpyObj('ToastrService', ['success', 'error']) }
      ],
      schemas: [NO_ERRORS_SCHEMA]
    }).compileComponents();

    fixture = TestBed.createComponent(BicomonComponent);
    component = fixture.componentInstance;
    fixture.detectChanges();
    await firstValueFrom(component.status$);
  });

  afterEach(() => fixture.destroy());

  it('should send only changed fields', () => {
    const key = component.form!.get('bicomonKey')!;
    expect(key.value).toBe('*****');

    key.setValue(' bcm_test ');
    key.markAsDirty();
    component.save();

    expect(systemService.updateSystem).toHaveBeenCalledOnceWith('', { bicomonKey: 'bcm_test' });
  });

  it('should only accept https addresses', () => {
    const url = component.form!.get('bicomonUrl')!;
    url.setValue('http://example.com');
    expect(url.valid).toBeFalse();
    url.setValue('');
    expect(url.valid).toBeTrue();
  });

  it('should explain the upload state', () => {
    expect(component.uploadState(status)).toContain('Working');
    expect(component.uploadState({ ...status, keySet: false })).toContain('Off');
    expect(component.uploadState({ ...status, lastStatus: 401 })).toContain('key');
    expect(component.uploadState({ ...status, lastStatus: 302 })).toContain('locked');
    expect(component.uploadState({ ...status, lastStatus: -1 })).toContain('not reached');
  });
});
